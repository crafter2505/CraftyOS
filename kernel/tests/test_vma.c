#include "tests.h"
#include "process.h"
#include "vma.h"
#include "vmm.h"
#include "kprintf.h"
#include "pmm.h"
#include <craftyos/mman.h>

#define TEST_VMA_MMAP_BASE 0x0000010000000000ULL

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

    const uint64_t rwx_region = 0x0000002000000000ULL;
    if (vma_register_region(parent, rwx_region, VMM_PAGE_SIZE,
                            PROT_READ | PROT_WRITE | PROT_EXEC,
                            VMA_ELF) == 0) {
        kprintf("  FAIL: registered a writable executable region\n");
        vma_munmap(parent, rwx_region, VMM_PAGE_SIZE);
        return;
    }
    kprintf("  PASS: rejected writable executable region\n");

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
    if (parent->vmas != 0 ||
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

    if (vma_munmap(parent, readonly_addr, VMM_PAGE_SIZE) != 0) {
        kprintf("  FAIL: read-only mapping cleanup\n");
        vma_unmap_all(parent);
        return;
    }

    // Test: mmap must skip pages mapped outside the VMA system.

    kprintf("\n=== VMA untracked mapping collision test ===\n");

    uint64_t collision_saved_pml4 = vmm_get_current_pml4();

    if (!parent->pml4_phys) {
        kprintf("  FAIL: parent has no address space\n");
        return;
    }

    vmm_switch_address_space(parent->pml4_phys);

    if (vmm_translate(TEST_VMA_MMAP_BASE) != 0) {
        kprintf("  FAIL: test address is already occupied\n");
        vmm_switch_address_space(collision_saved_pml4);
        return;
    }

    void *occupied_page = pmm_alloc_page();

    if (!occupied_page) {
        kprintf("  FAIL: physical page allocation\n");
        vmm_switch_address_space(collision_saved_pml4);
        return;
    }

    uint64_t occupied_phys = (uint64_t)occupied_page;

    if (vmm_map_user(TEST_VMA_MMAP_BASE, occupied_phys,
                     VMM_USER_RW) != 0) {
        kprintf("  FAIL: manual page mapping\n");
        pmm_free_page(occupied_page);
        vmm_switch_address_space(collision_saved_pml4);
        return;
    }

    volatile uint8_t *occupied_memory =
        (volatile uint8_t *)TEST_VMA_MMAP_BASE;

    occupied_memory[0] = 0xA7;

    vmm_switch_address_space(collision_saved_pml4);

    uint64_t collision_addr = 0;

    int collision_result = vma_mmap(
        parent,
        0,
        VMM_PAGE_SIZE,
        PROT_READ | PROT_WRITE,
        (uint32_t)flags,
        &collision_addr
    );

    vmm_switch_address_space(parent->pml4_phys);

    uint64_t mapped_phys =
        vmm_translate(TEST_VMA_MMAP_BASE) & 0x000FFFFFFFFFF000ULL;

    int occupied_page_ok =
        mapped_phys == (occupied_phys & 0x000FFFFFFFFFF000ULL) &&
        occupied_memory[0] == 0xA7;

    if (occupied_page_ok) {
        kprintf("  PASS: manually mapped page remains intact\n");
    } else {
        kprintf("  FAIL: manually mapped page was modified\n");
    }

    int fallback_ok =
        collision_result == 0 &&
        collision_addr != 0 &&
        collision_addr != TEST_VMA_MMAP_BASE &&
        vmm_translate(collision_addr) != 0;

    if (fallback_ok) {
        kprintf("  PASS: mmap skipped untracked occupied page\n");
        kprintf("  PASS: mmap returned a valid free range\n");
    } else {
        kprintf("  FAIL: mmap did not find a valid fallback range\n");
    }
    if (collision_result == 0 &&
        collision_addr != TEST_VMA_MMAP_BASE) {
        vma_munmap(parent, collision_addr, VMM_PAGE_SIZE);
    }
    vmm_unmap(TEST_VMA_MMAP_BASE);
    pmm_free_page(occupied_page);

    vmm_switch_address_space(collision_saved_pml4);

    kprintf("  PASS: collision test cleanup completed\n");

    /* === VMA hint and argument tests === */

    uint64_t test_hint = TEST_VMA_MMAP_BASE + 0x1000000ULL;
    uint64_t a = 0, b = 0;

    /* 1. Exact valid hint */
    if (vma_mmap(parent, test_hint, VMM_PAGE_SIZE,
                 PROT_READ | PROT_WRITE, (uint32_t)flags, &a) != 0 ||
        a != test_hint) {
        kprintf("  FAIL: exact valid hint\n");
        return;
    }
    kprintf("  PASS: exact valid hint\n");

    /* 2. Occupied VMA hint must fall back */
    if (vma_mmap(parent, test_hint, VMM_PAGE_SIZE,
                 PROT_READ | PROT_WRITE, (uint32_t)flags, &b) != 0 ||
        b == test_hint || vmm_translate(b) == 0) {
        kprintf("  FAIL: occupied hint fallback\n");
        vma_munmap(parent, a, VMM_PAGE_SIZE);
        return;
    }
    kprintf("  PASS: occupied hint falls back\n");

    vma_munmap(parent, a, VMM_PAGE_SIZE);
    vma_munmap(parent, b, VMM_PAGE_SIZE);

    /* 3. Invalid/unaligned hint falls back */
    a = 0;
    if (vma_mmap(parent, test_hint + 1, VMM_PAGE_SIZE,
                 PROT_READ | PROT_WRITE, (uint32_t)flags, &a) != 0 ||
        a == test_hint + 1 || (a & (VMM_PAGE_SIZE - 1)) != 0) {
        kprintf("  FAIL: unaligned hint fallback\n");
        return;
    }
    kprintf("  PASS: unaligned hint falls back\n");
    vma_munmap(parent, a, VMM_PAGE_SIZE);

    /* 4. Null hint chooses an available range */
    a = 0;
    if (vma_mmap(parent, 0, VMM_PAGE_SIZE,
                 PROT_READ | PROT_WRITE, (uint32_t)flags, &a) != 0 ||
        a == 0 || (a & (VMM_PAGE_SIZE - 1)) != 0) {
        kprintf("  FAIL: null hint mapping\n");
        return;
    }
    kprintf("  PASS: null hint mapping\n");
    vma_munmap(parent, a, VMM_PAGE_SIZE);

    /* 5. Invalid protection and flag combinations */
    if (vma_mmap(parent, 0, VMM_PAGE_SIZE, PROT_NONE,
                 (uint32_t)flags, &a) == 0 ||
        vma_mmap(parent, 0, VMM_PAGE_SIZE,
                 PROT_READ | 0x80000000U,
                 (uint32_t)flags, &a) == 0 ||
        vma_mmap(parent, 0, VMM_PAGE_SIZE,
                 PROT_READ | PROT_WRITE,
                 (uint32_t)(flags | 0x80000000U), &a) == 0 ||
        vma_mmap(parent, 0, VMM_PAGE_SIZE,
                 PROT_READ | PROT_WRITE,
                 MAP_SHARED | MAP_ANONYMOUS, &a) == 0) {
        kprintf("  FAIL: invalid mmap arguments accepted\n");
        return;
    }
    kprintf("  PASS: rejected invalid protections and flags\n");

    /* 6. Zero length and length overflow */
    if (vma_mmap(parent, 0, 0, PROT_READ,
                 (uint32_t)flags, &a) == 0 ||
        vma_mmap(parent, 0, ~0ULL, PROT_READ,
                 (uint32_t)flags, &a) == 0) {
        kprintf("  FAIL: invalid mmap length accepted\n");
        return;
    }
    kprintf("  PASS: rejected zero and overflowing lengths\n");

    /* 7. Invalid munmap arguments */
    if (vma_munmap(parent, test_hint + 1, VMM_PAGE_SIZE) == 0 ||
        vma_munmap(parent, test_hint, 0) == 0 ||
        vma_munmap(parent, test_hint, ~0ULL) == 0 ||
        vma_munmap(parent, USER_SPACE_MAX - VMM_PAGE_SIZE,
                   2 * VMM_PAGE_SIZE) == 0) {
        kprintf("  FAIL: invalid munmap arguments accepted\n");
        return;
    }
    kprintf("  PASS: rejected invalid munmap arguments\n");

    /* 8. munmap spanning multiple VMAs */
    uint64_t multi_a = TEST_VMA_MMAP_BASE + 0x2000000ULL;
    uint64_t multi_b = multi_a + 2 * VMM_PAGE_SIZE;

    if (vma_mmap(parent, multi_a, VMM_PAGE_SIZE,
                 PROT_READ | PROT_WRITE, (uint32_t)flags, &a) != 0 ||
        a != multi_a ||
        vma_mmap(parent, multi_b, VMM_PAGE_SIZE,
                 PROT_READ | PROT_WRITE, (uint32_t)flags, &b) != 0 ||
        b != multi_b) {
        kprintf("  FAIL: multi-VMA setup\n");
        vma_unmap_all(parent);
        return;
    }

    if (vma_munmap(parent, multi_a, 3 * VMM_PAGE_SIZE) != 0 ||
        vmm_translate(multi_a) != 0 ||
        vmm_translate(multi_b) != 0) {
        kprintf("  FAIL: munmap spanning multiple VMAs\n");
        vma_unmap_all(parent);
        return;
    }
    kprintf("  PASS: munmap spanning multiple VMAs\n");

    vma_unmap_all(parent);
    kprintf("=== VMA test done ===\n");
}