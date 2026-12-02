#include "tests.h"
#include "process.h"
#include "vma.h"
#include "vmm.h"
#include "kprintf.h"
#include <craftyos/mman.h>

void test_vma(void) {
    kprintf("\n=== VMA test ===\n");

    struct process *parent = process_current();
    if (!parent) {
        kprintf("  FAIL: no current process\n");
        return;
    }

    uint64_t flags = MAP_PRIVATE | MAP_ANONYMOUS;
    uint64_t addr = 0;

    if (vma_mmap(parent, 0, VMM_PAGE_SIZE,
                 PROT_READ | PROT_WRITE | PROT_EXEC,
                 (uint32_t)flags, &addr) == 0) {
        kprintf("  FAIL: accepted a writable executable mapping\n");
        vma_munmap(parent, addr, VMM_PAGE_SIZE);
        return;
    }
    kprintf("  PASS: rejected writable executable mapping\n");

    if (vma_mmap(parent, 0, 3 * VMM_PAGE_SIZE,
                 PROT_READ | PROT_WRITE,
                 (uint32_t)flags, &addr) != 0) {
        kprintf("  FAIL: anonymous mapping failed\n");
        return;
    }

    volatile uint8_t *memory = (volatile uint8_t *)addr;
    int zeroed = 1;
    for (uint64_t i = 0; i < 3 * VMM_PAGE_SIZE; i++) {
        if (memory[i] != 0) {
            zeroed = 0;
            break;
        }
    }

    if (!zeroed) {
        kprintf("  FAIL: anonymous pages were not zero-filled\n");
        vma_unmap_all(parent);
        return;
    }
    kprintf("  PASS: anonymous pages are zero-filled\n");

    memory[0] = 0x41;
    memory[VMM_PAGE_SIZE] = 0x52;
    memory[2 * VMM_PAGE_SIZE] = 0x63;

    if (vma_munmap(parent, addr + 1, VMM_PAGE_SIZE) == 0 ||
        vmm_translate(addr) == 0) {
        kprintf("  FAIL: unaligned munmap handling\n");
        vma_unmap_all(parent);
        return;
    }
    kprintf("  PASS: rejected unaligned munmap address\n");

    struct process child;
    uint8_t *child_bytes = (uint8_t *)&child;
    for (uint64_t i = 0; i < sizeof(child); i++) child_bytes[i] = 0;

    child.pml4_phys = vmm_create_address_space();
    if (!child.pml4_phys) {
        kprintf("  FAIL: child address-space allocation\n");
        vma_unmap_all(parent);
        return;
    }

    if (vma_clone_all(parent, &child) != 0) {
        kprintf("  FAIL: VMA clone failed\n");
        process_free_address_space(child.pml4_phys);
        vma_destroy_all(&child);
        vma_unmap_all(parent);
        return;
    }

    uint64_t saved_pml4 = vmm_get_current_pml4();
    uint64_t parent_phys = vmm_translate(addr);

    vmm_switch_address_space(child.pml4_phys);

    uint64_t child_phys = vmm_translate(addr);
    volatile uint8_t *child_memory = (volatile uint8_t *)addr;
    int child_copy_ok = child_phys != 0 &&
                        child_phys != parent_phys &&
                        child_memory[0] == 0x41 &&
                        child_memory[VMM_PAGE_SIZE] == 0x52 &&
                        child_memory[2 * VMM_PAGE_SIZE] == 0x63;

    if (child_phys != 0) child_memory[0] = 0x99;

    vmm_switch_address_space(saved_pml4);

    int parent_independent = memory[0] == 0x41;
    if (child_copy_ok && parent_independent) {
        kprintf("  PASS: cloned mapping has independent page contents\n");
    } else {
        kprintf("  FAIL: cloned mapping contents or isolation\n");
    }

    process_free_address_space(child.pml4_phys);
    vma_destroy_all(&child);

    if (vma_munmap(parent, addr + VMM_PAGE_SIZE, VMM_PAGE_SIZE) != 0 ||
        vmm_translate(addr) == 0 ||
        vmm_translate(addr + VMM_PAGE_SIZE) != 0 ||
        vmm_translate(addr + 2 * VMM_PAGE_SIZE) == 0) {
        kprintf("  FAIL: partial unmap did not preserve the surrounding pages\n");
        vma_unmap_all(parent);
        return;
    }
    kprintf("  PASS: partial unmap preserved surrounding pages\n");

    uint64_t middle = 0;
    if (vma_mmap(parent, addr + VMM_PAGE_SIZE, VMM_PAGE_SIZE,
                 PROT_READ | PROT_WRITE, (uint32_t)flags, &middle) != 0 ||
        middle != addr + VMM_PAGE_SIZE) {
        kprintf("  FAIL: reused the hole created by partial unmap\n");
        vma_unmap_all(parent);
        return;
    }
    kprintf("  PASS: reused the unmapped address range\n");

    vma_unmap_all(parent);
    if (parent->vmas == 0 ||
        vmm_translate(addr) != 0 ||
        vmm_translate(addr + VMM_PAGE_SIZE) != 0 ||
        vmm_translate(addr + 2 * VMM_PAGE_SIZE) != 0) {
        kprintf("  FAIL: VMA cleanup left mappings behind\n");
        return;
    }
    kprintf("  PASS: VMA cleanup removed mappings\n");

    uint64_t readonly_addr = 0;
    if (vma_mmap(parent, 0, VMM_PAGE_SIZE, PROT_READ,
                 (uint32_t)flags, &readonly_addr) != 0) {
        kprintf("  FAIL: read-only mapping failed\n");
        return;
    }

    uint64_t page_flags = vmm_get_page_flags(readonly_addr);
    int readonly_ok = (page_flags & VMM_USER) != 0 &&
                      (page_flags & VMM_WRITABLE) == 0 &&
                      (!vmm_nx_enabled() || (page_flags & VMM_NX) != 0);

    if (readonly_ok) {
        kprintf("  PASS: read-only mapping has expected page flags\n");
    } else {
        kprintf("  FAIL: read-only mapping page flags\n");
    }

    vma_unmap_all(parent);
    kprintf("=== VMA test done ===\n");
}