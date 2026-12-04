#include "vmm.h"
#include "address_space.h"
#include "pmm.h"
#include "kprintf.h"
#include "memory_map.h"
#include "io.h"

#define PML4_INDEX(v)   (((v) >> 39) & 0x1FF)
#define PDPT_INDEX(v)   (((v) >> 30) & 0x1FF)
#define PD_INDEX(v)     (((v) >> 21) & 0x1FF)
#define PT_INDEX(v)     (((v) >> 12) & 0x1FF)

static int is_canonical_address(uint64_t virt) {
    uint64_t upper = virt >> 48;
    return ((virt >> 47) & 1) ? upper == 0xFFFF : upper == 0;
}

static uint64_t current_pml4_phys = 0x10000;
static uint64_t kernel_pml4_phys = 0x10000;

#define IA32_EFER 0xC0000080
#define EFER_NXE  (1ULL << 11)

static int nx_enabled = 0;

#define PT_ENTRIES 512
#define PT_PHYS_MASK 0x000FFFFFFFFFF000ULL

static int cpu_has_nx(void) {
    uint32_t eax, ebx, ecx, edx;

    __asm__ volatile ("cpuid"
                      : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                      : "a"(0x80000000U), "c"(0));

    if (eax < 0x80000001U) return 0;

    __asm__ volatile ("cpuid"
                      : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                      : "a"(0x80000001U), "c"(0));

    (void)ebx;
    (void)ecx;
    return (edx & (1U << 20)) != 0;
}

int vmm_nx_enabled(void) {
    return nx_enabled;
}

static inline uint64_t *phys_to_ptr(uint64_t phys) {
    return (uint64_t *)(DIRECT_MAP_BASE + phys);
}

static uint64_t *get_current_pml4_ptr(void) {
    return (uint64_t *)(DIRECT_MAP_BASE + current_pml4_phys);
}

struct pt_walk_state {
    uint64_t virt;
    uint64_t *pml4_slot;
    uint64_t *pdpt_slot;
    uint64_t *pd_slot;

    uint64_t old_pml4_entry;
    uint64_t old_pdpt_entry;
    uint64_t old_pd_entry;

    uint64_t allocated[3];
    int allocated_count;
    int huge_level;
};

static void pt_walk_state_init(struct pt_walk_state *state) {
    state->virt = 0;
    state->pml4_slot = 0;
    state->pdpt_slot = 0;
    state->pd_slot = 0;

    state->old_pml4_entry = 0;
    state->old_pdpt_entry = 0;
    state->old_pd_entry = 0;

    state->allocated_count = 0;
    state->huge_level = 0;
}

static void pt_walk_rollback(struct pt_walk_state *state) {
    if (state->pd_slot)
        *state->pd_slot = state->old_pd_entry;

    if (state->pdpt_slot)
        *state->pdpt_slot = state->old_pdpt_entry;

    if (state->pml4_slot)
        *state->pml4_slot = state->old_pml4_entry;

    // Free newly allocated tables in reverse allocation order.
    while (state->allocated_count > 0) {
        uint64_t phys = state->allocated[--state->allocated_count];
        pmm_free_page((void *)(uintptr_t)phys);
    }

    vmm_invlpg(state->virt);
}

static int pt_alloc_table(uint64_t *parent_slot,
                          uint64_t flags,
                          struct pt_walk_state *state,
                          uint64_t *entry_out) {
    uint64_t phys = (uint64_t)pmm_alloc_page();
    if (!phys) return -1;

    uint64_t *table = phys_to_ptr(phys);

    for (int i = 0; i < PT_ENTRIES; i++)
        table[i] = 0;

    state->allocated[state->allocated_count++] = phys;

    *parent_slot = phys | flags;
    *entry_out = *parent_slot;

    return 0;
}

static uint64_t *pt_walk_ex(uint64_t virt, int allocate, int user, struct pt_walk_state *provided_state) {
    struct pt_walk_state local_state;
    struct pt_walk_state *state =
        provided_state ? provided_state : &local_state;

    pt_walk_state_init(state);
    state->virt = virt;

    if (!is_canonical_address(virt))
        return 0;

    uint64_t pml4_idx = PML4_INDEX(virt);
    uint64_t pdpt_idx = PDPT_INDEX(virt);
    uint64_t pd_idx   = PD_INDEX(virt);
    uint64_t pt_idx   = PT_INDEX(virt);

    uint64_t intermediate_flags = VMM_PRESENT | VMM_WRITABLE;
    if (user)
        intermediate_flags |= VMM_USER;

    uint64_t *current_pml4 = get_current_pml4_ptr();

    // PML4 -> PDPT
    state->pml4_slot = &current_pml4[pml4_idx];
    state->old_pml4_entry = *state->pml4_slot;

    uint64_t pml4_entry = *state->pml4_slot;

    if (!(pml4_entry & VMM_PRESENT)) {
        if (!allocate ||
            pt_alloc_table(state->pml4_slot, intermediate_flags, state, &pml4_entry) != 0)
            goto fail;
    } else if (user) {
        *state->pml4_slot |= VMM_USER;
        pml4_entry = *state->pml4_slot;
    }

    uint64_t *pdpt = phys_to_ptr(pml4_entry & PT_PHYS_MASK);

    // PDPT -> PD
    state->pdpt_slot = &pdpt[pdpt_idx];
    state->old_pdpt_entry = *state->pdpt_slot;

    uint64_t pdpt_entry = *state->pdpt_slot;

    if (!(pdpt_entry & VMM_PRESENT)) {
        if (!allocate ||
            pt_alloc_table(state->pdpt_slot, intermediate_flags,
                           state, &pdpt_entry) != 0)
            goto fail;
    } else if (user) {
        *state->pdpt_slot |= VMM_USER;
        pdpt_entry = *state->pdpt_slot;
    }

    // A 1 GiB mapping is already a leaf.
    if (pdpt_entry & VMM_HUGE) {
        state->huge_level = 3;
        return state->pdpt_slot;
    }

    uint64_t *pd = phys_to_ptr(pdpt_entry & PT_PHYS_MASK);

    // PD -> PT
    state->pd_slot = &pd[pd_idx];
    state->old_pd_entry = *state->pd_slot;

    uint64_t pd_entry = *state->pd_slot;

    if (!(pd_entry & VMM_PRESENT)) {
        if (!allocate ||
            pt_alloc_table(state->pd_slot, intermediate_flags,
                           state, &pd_entry) != 0)
            goto fail;
    } else if (user) {
        *state->pd_slot |= VMM_USER;
        pd_entry = *state->pd_slot;
    }

    // A 2 MiB mapping is already a leaf.
    if (pd_entry & VMM_HUGE) {
        state->huge_level = 2;
        return state->pd_slot;
    }

    uint64_t *pt = phys_to_ptr(pd_entry & PT_PHYS_MASK);

    return &pt[pt_idx];

fail:
    pt_walk_rollback(state);
    return 0;
}

static uint64_t *pt_walk(uint64_t virt, int allocate, int user) {
    return pt_walk_ex(virt, allocate, user, 0);
}

void vmm_init(void) {
    struct boot_info *boot_info = memory_map_get_boot_info();
    current_pml4_phys = boot_info ? boot_info->pml4_phys : 0x10000;
    kernel_pml4_phys = current_pml4_phys;

    if (cpu_has_nx()) {
        uint64_t efer = rdmsr(IA32_EFER);
        wrmsr(IA32_EFER, efer | EFER_NXE);
        nx_enabled = 1;
        kprintf("  VMM: NX page protection enabled\n");
    } else {
        kprintf("  VMM: NX unavailable; execute protection disabled\n");
    }

    kprintf("  VMM: PML4 phys 0x%x virt 0x%x\n",
            current_pml4_phys,
            (uint64_t)get_current_pml4_ptr());
}

int vmm_map(uint64_t virt, uint64_t phys, uint64_t flags) {
    if (!is_canonical_address(virt)) return -1;
    if ((virt & (VMM_PAGE_SIZE - 1)) != 0) return -1;
    if ((phys & (VMM_PAGE_SIZE - 1)) != 0) return -1;
    if ((flags & VMM_NX) && !nx_enabled) return -1;

    int user = (flags & VMM_USER) ? 1 : 0;

    struct pt_walk_state state;

    uint64_t *entry = pt_walk_ex(virt, 1, user, &state);
    if (!entry)
        return -1;

    // Do not overwrite an existing 1 GiB or 2 MiB mapping.
    if (state.huge_level != 0) {
        pt_walk_rollback(&state);
        return -1;
    }

    *entry = (phys & PT_PHYS_MASK) | flags | VMM_PRESENT;

    vmm_invlpg(virt);
    return 0;
}

static int pt_is_empty(uint64_t *table) {
    for (int i = 0; i < PT_ENTRIES; i++) {
        if (table[i] & VMM_PRESENT)
            return 0;
    }

    return 1;
}

void vmm_unmap(uint64_t virt) {
    if (!is_canonical_address(virt))
        return;
    if ((virt & (VMM_PAGE_SIZE - 1)) != 0)
        return;

    struct pt_walk_state state;

    uint64_t *entry = pt_walk_ex(virt, 0, 0, &state);

    if (!entry || !(*entry & VMM_PRESENT))
        return;

    // This function unmaps 4 KiB pages only.
    // Do not accidentally remove an entire huge-page mapping.
    if (state.huge_level != 0)
        return;

    *entry = 0;
    vmm_invlpg(virt);

    // Upper-half page tables are shared with the kernel.
    // Never reclaim them here.
    if (PML4_INDEX(virt) >= 256)
        return;

    // Reclaim an empty PT.
    uint64_t pt_phys = *state.pd_slot & PT_PHYS_MASK;
    uint64_t *pt = phys_to_ptr(pt_phys);

    if (!pt_is_empty(pt))
        return;

    *state.pd_slot = 0;
    pmm_free_page((void *)(uintptr_t)pt_phys);

    // Reclaim an empty PD.
    uint64_t pd_phys = *state.pdpt_slot & PT_PHYS_MASK;
    uint64_t *pd = phys_to_ptr(pd_phys);

    if (!pt_is_empty(pd))
        return;

    *state.pdpt_slot = 0;
    pmm_free_page((void *)(uintptr_t)pd_phys);

    // Reclaim an empty PDPT.
    uint64_t pdpt_phys = *state.pml4_slot & PT_PHYS_MASK;
    uint64_t *pdpt = phys_to_ptr(pdpt_phys);

    if (!pt_is_empty(pdpt))
        return;

    *state.pml4_slot = 0;
    pmm_free_page((void *)(uintptr_t)pdpt_phys);
}

uint64_t vmm_translate(uint64_t virt) {
    if (!is_canonical_address(virt)) return 0;

    uint64_t pml4_entry = get_current_pml4_ptr()[PML4_INDEX(virt)];
    if (!(pml4_entry & VMM_PRESENT)) return 0;
    uint64_t *pdpt = phys_to_ptr(pml4_entry & 0x000FFFFFFFFFF000ULL);

    uint64_t pdpt_entry = pdpt[PDPT_INDEX(virt)];
    if (!(pdpt_entry & VMM_PRESENT)) return 0;
    if (pdpt_entry & VMM_HUGE) {
        uint64_t base = pdpt_entry & 0x000FFFFFC0000000ULL;
        return base + (virt & 0x3FFFFFFF);
    }
    uint64_t *pd = phys_to_ptr(pdpt_entry & 0x000FFFFFFFFFF000ULL);

    uint64_t pd_entry = pd[PD_INDEX(virt)];
    if (!(pd_entry & VMM_PRESENT)) return 0;
    if (pd_entry & VMM_HUGE) {
        uint64_t base = pd_entry & 0x000FFFFFFFE00000ULL;
        return base + (virt & 0x1FFFFF);
    }
    uint64_t *pt = phys_to_ptr(pd_entry & 0x000FFFFFFFFFF000ULL);

    uint64_t pt_entry = pt[PT_INDEX(virt)];
    if (!(pt_entry & VMM_PRESENT)) return 0;
    uint64_t base = pt_entry & 0x000FFFFFFFFFF000ULL;
    return base + (virt & 0xFFF);
}

uint64_t vmm_alloc_page(uint64_t virt, uint64_t flags) {
    uint64_t phys = (uint64_t)pmm_alloc_page();
    if (!phys) return 0;

    if (vmm_map(virt, phys, flags) != 0) {
        pmm_free_page((void *)phys);
        return 0;
    }
    return virt;
}

void vmm_invlpg(uint64_t virt) {
    if (!is_canonical_address(virt)) return;
    __asm__ volatile ("invlpg (%0)" : : "r"(virt) : "memory");
}

int vmm_map_user(uint64_t virt, uint64_t phys, uint64_t flags) {
    return vmm_map(virt, phys, flags | VMM_USER);
}

uint64_t vmm_get_page_flags(uint64_t virt) {
    uint64_t *entry = pt_walk(virt, 0, 0);
    if (!entry || !(*entry & VMM_PRESENT)) return 0;
    return *entry & (VMM_WRITABLE | VMM_USER | VMM_NX);
}

int vmm_is_user_accessible(uint64_t virt) {
    if (!is_canonical_address(virt)) return 0;

    uint64_t pml4_entry = get_current_pml4_ptr()[PML4_INDEX(virt)];
    if (!(pml4_entry & VMM_PRESENT)) return 0;
    if (!(pml4_entry & VMM_USER)) return 0;

    uint64_t *pdpt = phys_to_ptr(pml4_entry & 0x000FFFFFFFFFF000ULL);
    uint64_t pdpt_entry = pdpt[PDPT_INDEX(virt)];
    if (!(pdpt_entry & VMM_PRESENT)) return 0;
    if (!(pdpt_entry & VMM_USER)) return 0;
    if (pdpt_entry & VMM_HUGE) return 1;

    uint64_t *pd = phys_to_ptr(pdpt_entry & 0x000FFFFFFFFFF000ULL);
    uint64_t pd_entry = pd[PD_INDEX(virt)];
    if (!(pd_entry & VMM_PRESENT)) return 0;
    if (!(pd_entry & VMM_USER)) return 0;
    if (pd_entry & VMM_HUGE) return 1;

    uint64_t *pt = phys_to_ptr(pd_entry & 0x000FFFFFFFFFF000ULL);
    uint64_t pt_entry = pt[PT_INDEX(virt)];
    if (!(pt_entry & VMM_PRESENT)) return 0;
    if (!(pt_entry & VMM_USER)) return 0;

    return 1;
}

int vmm_is_user_range(uint64_t ptr, uint64_t len) {
    if (len == 0) return 1;
    if (ptr + len < ptr) return 0;
    if (ptr >= USER_SPACE_MAX) return 0;
    if (ptr + len > USER_SPACE_MAX) return 0;

    uint64_t start_page = ptr & ~0xFFFULL;
    uint64_t end_page   = (ptr + len - 1) & ~0xFFFULL;

    for (uint64_t p = start_page; p <= end_page; p += 0x1000) {
        if (!vmm_is_user_accessible(p)) {
            return 0;
        }
    }

    return 1;
}

uint64_t vmm_get_kernel_pml4(void) {
    return kernel_pml4_phys;
}

uint64_t vmm_create_address_space(void) {
    uint64_t new_pml4_phys = (uint64_t)pmm_alloc_page();
    if (!new_pml4_phys) return 0;
    uint64_t *new_pml4 = phys_to_ptr(new_pml4_phys);
    uint64_t *kernel_pml4 = phys_to_ptr(kernel_pml4_phys);

    for (int i = 0; i < 256; i++) {
        new_pml4[i] = 0;
    }
    for (int i = 256; i < 512; i++) {
        new_pml4[i] = kernel_pml4[i];
    }

    return new_pml4_phys;
}

void vmm_destroy_address_space(uint64_t pml4_phys) {
    if (pml4_phys == 0) return;
    if (pml4_phys == kernel_pml4_phys) return;

    uint64_t *pml4_ptr = (uint64_t *)(DIRECT_MAP_BASE + pml4_phys);

    for (int i = 0; i < 256; i++) {
        uint64_t entry = pml4_ptr[i];
        if (!(entry & VMM_PRESENT)) continue;
    }

    pmm_free_page((void *)pml4_phys);
}

void vmm_switch_address_space(uint64_t pml4_phys) {
    if (pml4_phys == 0) return;

    uint64_t *pml4 = phys_to_ptr(pml4_phys);
    if (!(pml4[511] & VMM_PRESENT)) {
        kprintf("  VMM: switch to BROKEN PML4 0x%x [511]=0x%x [256]=0x%x\n",
                pml4_phys, pml4[511], pml4[256]);
        for (;;) __asm__ volatile ("cli; hlt");
    }

    current_pml4_phys = pml4_phys;
    __asm__ volatile ("mov %0, %%cr3" : : "r"(pml4_phys) : "memory");
}

void vmm_set_current_address_space(uint64_t pml4_phys) {
    if (pml4_phys != 0) {
        current_pml4_phys = pml4_phys;
    }
}

uint64_t vmm_get_current_pml4(void) {
    return current_pml4_phys;
}
