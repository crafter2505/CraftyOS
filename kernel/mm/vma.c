#include "vma.h"
#include "process.h"
#include "vmm.h"
#include "pmm.h"
#include "kmalloc.h"
#include "address_space.h"
#include <stdint.h>
#include <craftyos/mman.h>

#define VMA_MMAP_BASE  0x0000010000000000ULL
#define VMA_MMAP_LIMIT (USER_SPACE_MAX - 0x100000000ULL)

static int round_length(uint64_t length, uint64_t *rounded) {
    if (length == 0 || length > UINT64_MAX - (VMM_PAGE_SIZE - 1)) return -1;

    *rounded = (length + VMM_PAGE_SIZE - 1) &
               ~((uint64_t)VMM_PAGE_SIZE - 1);
    return 0;
}

static int range_is_free(uint64_t start, uint64_t end) {
    for (uint64_t addr = start; addr < end; addr += VMM_PAGE_SIZE) {
        if (vmm_translate(addr) != 0) return 0;
    }

    return 1;
}

static int range_overlaps_vma(struct process *process, uint64_t start, uint64_t end) {
    for (struct vm_area *area = process->vmas; area; area = area->next) {
        if (start < area->end && area->start < end) return 1;
    }

    return 0;
}

int vma_register_region(struct process *process, uint64_t start, uint64_t length, uint32_t prot, uint32_t kind) {
    if (!process || !process->pml4_phys || length == 0) return -1;
    if ((start & (VMM_PAGE_SIZE - 1)) != 0) return -1;
    if ((length & (VMM_PAGE_SIZE - 1)) != 0) return -1;
    if (start >= USER_SPACE_MAX || length > USER_SPACE_MAX - start) return -1;
    if (prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC)) return -1;
    if ((prot & (PROT_WRITE | PROT_EXEC)) == (PROT_WRITE | PROT_EXEC)) return -1;
    if (kind != VMA_ELF && kind != VMA_STACK) return -1;

    uint64_t end = start + length;
    if (range_overlaps_vma(process, start, end)) return -1;

    struct vm_area *area = (struct vm_area *)kmalloc(sizeof(struct vm_area));
    if (!area) return -1;

    area->start = start;
    area->end = end;
    area->prot = prot;
    area->flags = kind;

    struct vm_area **link = &process->vmas;
    while (*link && (*link)->start < start) link = &(*link)->next;
    area->next = *link;
    *link = area;
    return 0;
}

static int find_free_range(uint64_t candidate, uint64_t limit,
                           uint64_t length, uint64_t *start_out) {
    while (candidate <= limit &&
           length <= limit - candidate) {
        uint64_t end = candidate + length;
        uint64_t conflict = candidate;

        while (conflict < end &&
               vmm_translate(conflict) == 0) {
            conflict += VMM_PAGE_SIZE;
        }

        if (conflict == end) {
            *start_out = candidate;
            return 0;
        }

        candidate = conflict + VMM_PAGE_SIZE;
    }

    return -1;
}

static int find_gap(struct process *process, uint64_t length, uint64_t *start_out) {
    uint64_t candidate = VMA_MMAP_BASE;

    for (struct vm_area *area = process->vmas;
         area;
         area = area->next) {

        if (area->end <= candidate) {
            continue;
        }
        if (area->start > candidate &&
            find_free_range(candidate, area->start, length, start_out) == 0) {
            return 0;
        }
        if (area->end > candidate) {
            candidate = area->end;
        }

        candidate = (candidate + VMM_PAGE_SIZE - 1) &
                    ~((uint64_t)VMM_PAGE_SIZE - 1);
    }
    return find_free_range(candidate, VMA_MMAP_LIMIT, length, start_out);
}

static uint64_t page_flags_from_prot(uint32_t prot) {
    uint64_t flags = 0;

    if (prot & PROT_WRITE) flags |= VMM_WRITABLE;
    if (!(prot & PROT_EXEC) && vmm_nx_enabled()) flags |= VMM_NX;

    return flags;
}

static void clear_mapped_pages(uint64_t start, uint64_t end) {
    for (uint64_t addr = start; addr < end; addr += VMM_PAGE_SIZE) {
        uint64_t phys = vmm_translate(addr);
        if (phys == 0) continue;

        vmm_unmap(addr);
        pmm_free_page((void *)(phys & 0x000FFFFFFFFFF000ULL));
    }
}

int vma_mmap(struct process *process, uint64_t hint, uint64_t length, uint32_t prot, uint32_t flags, uint64_t *mapped_addr) {
    if (!process || !process->pml4_phys || !mapped_addr) return -1;
    if (flags != (MAP_PRIVATE | MAP_ANONYMOUS)) return -1;
    if (prot == PROT_NONE || (prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC))) return -1;
    if ((prot & (PROT_WRITE | PROT_EXEC)) == (PROT_WRITE | PROT_EXEC)) return -1;

    uint64_t rounded;
    if (round_length(length, &rounded) != 0) return -1;

    uint64_t saved_pml4 = vmm_get_current_pml4();
    vmm_switch_address_space(process->pml4_phys);

    uint64_t start = 0;
    int hint_valid = hint != 0 &&
                     (hint & (VMM_PAGE_SIZE - 1)) == 0 &&
                     hint >= VMA_MMAP_BASE &&
                     hint <= VMA_MMAP_LIMIT &&
                     rounded <= VMA_MMAP_LIMIT - hint;

    if (hint_valid &&
        !range_overlaps_vma(process, hint, hint + rounded) &&
        range_is_free(hint, hint + rounded)) {
        start = hint;
    } else if (find_gap(process, rounded, &start) != 0) {
        vmm_switch_address_space(saved_pml4);
        return -1;
    }

    struct vm_area *area = (struct vm_area *)kmalloc(sizeof(struct vm_area));
    if (!area) {
        vmm_switch_address_space(saved_pml4);
        return -1;
    }

    area->start = start;
    area->end = start + rounded;
    area->prot = prot;
    area->flags = VMA_ANONYMOUS;
    area->next = 0;

    uint64_t page_flags = page_flags_from_prot(prot);

    for (uint64_t addr = start; addr < start + rounded; addr += VMM_PAGE_SIZE) {
        uint64_t phys = (uint64_t)pmm_alloc_page();
        if (!phys) {
            clear_mapped_pages(start, addr);
            kfree(area);
            vmm_switch_address_space(saved_pml4);
            return -1;
        }

        uint8_t *page = (uint8_t *)(DIRECT_MAP_BASE + phys);
        for (uint64_t i = 0; i < VMM_PAGE_SIZE; i++) page[i] = 0;

        if (vmm_map_user(addr, phys, page_flags) != 0) {
            pmm_free_page((void *)phys);
            clear_mapped_pages(start, addr);
            kfree(area);
            vmm_switch_address_space(saved_pml4);
            return -1;
        }
    }

    struct vm_area **link = &process->vmas;
    while (*link && (*link)->start < start) link = &(*link)->next;
    area->next = *link;
    *link = area;

    *mapped_addr = start;
    vmm_switch_address_space(saved_pml4);
    return 0;
}

int vma_munmap(struct process *process, uint64_t addr, uint64_t length) {
    if (!process || !process->pml4_phys || length == 0) return -1;
    if ((addr & (VMM_PAGE_SIZE - 1)) != 0) return -1;
    if (addr >= USER_SPACE_MAX) return -1;

    uint64_t rounded;
    if (round_length(length, &rounded) != 0) return -1;
    if (rounded > USER_SPACE_MAX - addr) return -1;

    uint64_t end = addr + rounded;
    struct vm_area *split = 0;

    for (struct vm_area *area = process->vmas; area; area = area->next) {
        if (addr > area->start && end < area->end) {
            split = (struct vm_area *)kmalloc(sizeof(struct vm_area));
            if (!split) return -1;
            break;
        }
    }

    uint64_t saved_pml4 = vmm_get_current_pml4();
    vmm_switch_address_space(process->pml4_phys);

    struct vm_area **link = &process->vmas;
    while (*link) {
        struct vm_area *area = *link;

        if (addr >= area->end || end <= area->start) {
            link = &area->next;
            continue;
        }

        uint64_t cut_start = addr > area->start ? addr : area->start;
        uint64_t cut_end = end < area->end ? end : area->end;
        clear_mapped_pages(cut_start, cut_end);

        if (addr <= area->start && end >= area->end) {
            *link = area->next;
            kfree(area);
            continue;
        }

        if (addr <= area->start) {
            area->start = cut_end;
            link = &area->next;
            continue;
        }

        if (end >= area->end) {
            area->end = cut_start;
            link = &area->next;
            continue;
        }

        split->start = cut_end;
        split->end = area->end;
        split->prot = area->prot;
        split->flags = area->flags;
        split->next = area->next;
        area->end = cut_start;
        area->next = split;
        split = 0;
        link = &area->next->next;
    }

    if (split) kfree(split);
    vmm_switch_address_space(saved_pml4);
    return 0;
}

int vma_clone_all(struct process *parent, struct process *child) {
    if (!parent || !parent->pml4_phys ||
        !child || !child->pml4_phys) return -1;

    uint64_t saved_pml4 = vmm_get_current_pml4();
    struct vm_area **tail = &child->vmas;

    for (struct vm_area *source = parent->vmas; source; source = source->next) {
        struct vm_area *copy = (struct vm_area *)kmalloc(sizeof(struct vm_area));
        if (!copy) {
            vmm_switch_address_space(saved_pml4);
            return -1;
        }

        copy->start = source->start;
        copy->end = source->end;
        copy->prot = source->prot;
        copy->flags = source->flags;
        copy->next = 0;
        *tail = copy;
        tail = &copy->next;

        for (uint64_t addr = source->start; addr < source->end; addr += VMM_PAGE_SIZE) {
            vmm_switch_address_space(parent->pml4_phys);
            uint64_t parent_phys = vmm_translate(addr);
            if (parent_phys == 0) {
                vmm_switch_address_space(saved_pml4);
                return -1;
            }

            uint64_t child_phys = (uint64_t)pmm_alloc_page();
            if (!child_phys) {
                vmm_switch_address_space(saved_pml4);
                return -1;
            }

            uint8_t *src = (uint8_t *)(DIRECT_MAP_BASE +
                           (parent_phys & 0x000FFFFFFFFFF000ULL));
            uint8_t *dst = (uint8_t *)(DIRECT_MAP_BASE + child_phys);
            for (uint64_t i = 0; i < VMM_PAGE_SIZE; i++) dst[i] = src[i];

            vmm_switch_address_space(child->pml4_phys);
            if (vmm_map_user(addr, child_phys,
                             page_flags_from_prot(source->prot)) != 0) {
                pmm_free_page((void *)child_phys);
                vmm_switch_address_space(saved_pml4);
                return -1;
            }
        }
    }

    vmm_switch_address_space(saved_pml4);
    return 0;
}

void vma_unmap_all(struct process *process) {
    if (!process) return;

    while (process->vmas) {
        uint64_t start = process->vmas->start;
        uint64_t length = process->vmas->end - start;
        if (vma_munmap(process, start, length) != 0) return;
    }
}

void vma_destroy_all(struct process *process) {
    if (!process) return;

    while (process->vmas) {
        struct vm_area *next = process->vmas->next;
        kfree(process->vmas);
        process->vmas = next;
    }
}
