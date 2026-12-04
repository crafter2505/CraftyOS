#include "tests.h"
#include "vmm.h"
#include "pmm.h"
#include "kprintf.h"

static void test_vmm_page_table_reclamation(void) {
    kprintf("\n=== VMM page-table reclamation test ===\n");

    // PML4 index 128: a separate lower-half region.
    // Expected to have no existing page-table hierarchy.
    const uint64_t base = 0x0000400000000000ULL;
    const int cycles = 16;

    if (vmm_translate(base) != 0 ||
        vmm_translate(base + VMM_PAGE_SIZE) != 0) {
        kprintf("  FAIL: test virtual region is already occupied\n");
        return;
    }

    /*
     * Test 1: Repeated single-page allocation and reclamation.
     *
     * One data page + three intermediate page-table pages
     * should be allocated.
     */
    for (int i = 0; i < cycles; i++) {
        uint64_t before = pmm_get_free_pages();

        void *page = pmm_alloc_page();
        if (!page) {
            kprintf("  FAIL: data-page allocation at cycle %d\n", (long)i);
            return;
        }

        uint64_t phys = (uint64_t)page;

        if (vmm_map(base, phys, VMM_KERNEL_RW) != 0) {
            pmm_free_page(page);
            kprintf("  FAIL: mapping at cycle %d\n", (long)i);
            return;
        }

        uint64_t after_map = pmm_get_free_pages();

        if (vmm_translate(base) != phys) {
            vmm_unmap(base);
            pmm_free_page(page);
            kprintf("  FAIL: translation at cycle %d\n", (long)i);
            return;
        }

        // A fresh hierarchy should consume:
        // 1 data page + 3 page-table pages.
        if (before - after_map != 4) {
            vmm_unmap(base);
            pmm_free_page(page);
            kprintf("  FAIL: unexpected allocation count at cycle %d"
                    " (before=%d after=%d)\n",
                    (long)i, (long)before, (long)after_map);
            return;
        }

        vmm_unmap(base);

        uint64_t after_unmap = pmm_get_free_pages();

        if (vmm_translate(base) != 0) {
            pmm_free_page(page);
            kprintf("  FAIL: mapping survived unmap at cycle %d\n",
                    (long)i);
            return;
        }

        // Three intermediate tables should be reclaimed.
        // The physical data page is still allocated.
        if (after_unmap != before - 1) {
            pmm_free_page(page);
            kprintf("  FAIL: page-table reclamation at cycle %d"
                    " (expected=%d actual=%d)\n",
                    (long)i, (long)(before - 1), (long)after_unmap);
            return;
        }

        pmm_free_page(page);

        if (pmm_get_free_pages() != before) {
            kprintf("  FAIL: memory leak after cycle %d\n", (long)i);
            return;
        }
    }

    kprintf("  PASS: all three page-table levels reclaimed"
            " across %d cycles\n", (long)cycles);

    /*
     * Test 2: Two mappings sharing the same PT.
     *
     * Removing one page must not reclaim the PT while
     * the neighboring mapping still exists.
     */
    uint64_t before = pmm_get_free_pages();

    void *page1 = pmm_alloc_page();
    void *page2 = pmm_alloc_page();

    if (!page1 || !page2) {
        if (page1) pmm_free_page(page1);
        if (page2) pmm_free_page(page2);

        kprintf("  FAIL: shared-table physical allocation\n");
        return;
    }

    uint64_t phys1 = (uint64_t)page1;
    uint64_t phys2 = (uint64_t)page2;

    if (vmm_map(base, phys1, VMM_KERNEL_RW) != 0 ||
        vmm_map(base + VMM_PAGE_SIZE, phys2, VMM_KERNEL_RW) != 0) {

        vmm_unmap(base);
        vmm_unmap(base + VMM_PAGE_SIZE);

        pmm_free_page(page1);
        pmm_free_page(page2);

        kprintf("  FAIL: shared-table mapping setup\n");
        return;
    }

    uint64_t after_both_mapped = pmm_get_free_pages();

    if (vmm_translate(base) != phys1 ||
        vmm_translate(base + VMM_PAGE_SIZE) != phys2) {

        vmm_unmap(base);
        vmm_unmap(base + VMM_PAGE_SIZE);

        pmm_free_page(page1);
        pmm_free_page(page2);

        kprintf("  FAIL: shared-table initial translations\n");
        return;
    }

    vmm_unmap(base);

    uint64_t after_first_unmap = pmm_get_free_pages();

    if (vmm_translate(base) != 0 ||
        vmm_translate(base + VMM_PAGE_SIZE) != phys2 ||
        after_first_unmap != after_both_mapped) {

        vmm_unmap(base + VMM_PAGE_SIZE);

        pmm_free_page(page1);
        pmm_free_page(page2);

        kprintf("  FAIL: reclaimed a page table still in use\n");
        return;
    }

    kprintf("  PASS: preserved shared page tables\n");

    vmm_unmap(base + VMM_PAGE_SIZE);

    uint64_t after_second_unmap = pmm_get_free_pages();

    if (vmm_translate(base + VMM_PAGE_SIZE) != 0 ||
        after_second_unmap != before - 2) {

        pmm_free_page(page1);
        pmm_free_page(page2);

        kprintf("  FAIL: final shared page-table reclamation\n");
        return;
    }

    pmm_free_page(page1);
    pmm_free_page(page2);

    if (pmm_get_free_pages() != before) {
        kprintf("  FAIL: shared-table cleanup leaked memory\n");
        return;
    }

    kprintf("  PASS: reclaimed shared hierarchy after final unmap\n");
    kprintf("=== VMM page-table reclamation test done ===\n");
}

void test_vmm(void) {
    kprintf("\nVMM Test:\n");

    const uint64_t noncanonical_virt = 0x0000800000200000ULL;
    uint64_t free_before = pmm_get_free_pages();
    if (vmm_map(noncanonical_virt, 0x200000, VMM_KERNEL_RW) == 0 ||
        vmm_translate(noncanonical_virt) != 0 ||
        pmm_get_free_pages() != free_before) {
        kprintf("  [0] FAIL: non-canonical address was not rejected\n");
        return;
    }
    kprintf("  [0] PASS: non-canonical address rejected\n");

    uint64_t test_virt = 0xDEADB000ULL;
    uint64_t phys1 = (uint64_t)pmm_alloc_page();
    kprintf(" [1] Allocated phys page: 0x%x\n", phys1);

    if (vmm_map(test_virt, phys1, VMM_KERNEL_RW) != 0) {
        kprintf("  [1] FAIL: vmm_map returned error\n");
        pmm_free_page((void *)phys1);
        return;
    }

    volatile uint64_t *test = (volatile uint64_t *)test_virt;
    *test = 0xCAFEBABE12345678ULL;
    uint64_t read_back = *test;
    uint64_t translated = vmm_translate(test_virt);

    if (read_back == 0xCAFEBABE12345678ULL && translated == phys1) {
        kprintf("  [1] PASS: map/read/translate roundtrip\n");
    } else {
        kprintf("  [1] FAIL: read=0x%x translated=0x%x\n", read_back, translated);
    }

    vmm_unmap(test_virt);
    pmm_free_page((void *)phys1);

     uint64_t base = 0xC0DE0000ULL;
    uint64_t p1 = (uint64_t)pmm_alloc_page();
    uint64_t p2 = (uint64_t)pmm_alloc_page();
    uint64_t p3 = (uint64_t)pmm_alloc_page();

    vmm_map(base,           p1, VMM_KERNEL_RW);
    vmm_map(base + 0x1000,  p2, VMM_KERNEL_RW);
    vmm_map(base + 0x2000,  p3, VMM_KERNEL_RW);

       int ok = 1;
    if (vmm_translate(base)          != p1) ok = 0;
    if (vmm_translate(base + 0x1000) != p2) ok = 0;
    if (vmm_translate(base + 0x2000) != p3) ok = 0;

    vmm_unmap(base + 0x1000);

    if (vmm_translate(base + 0x1000) != 0) ok = 0;
    if (vmm_translate(base)          != p1) ok = 0;
    if (vmm_translate(base + 0x2000) != p3) ok = 0;

    if (ok) {
        kprintf("  [2] PASS: three pages, middle unmapped\n");
    } else {
        kprintf("  [2] FAIL\n");
    }

    vmm_unmap(base);
    vmm_unmap(base + 0x2000);
    pmm_free_page((void *)p1);
    pmm_free_page((void *)p2);
    pmm_free_page((void *)p3);

    uint64_t huge = vmm_translate(0x100000);
    if (huge == 0x100000) {
        kprintf("  [3] PASS: 2 MB huge page translation\n");
    } else {
        kprintf("  [3] FAIL: 0x100000 -> 0x%x\n", huge);
    }

    uint64_t unmapped = vmm_translate(0xBAD000000ULL);
    if (unmapped == 0) {
        kprintf("  [4] PASS: unmapped address returns 0\n");
    } else {
        kprintf("  [4] FAIL: 0xBAD000000 -> 0x%x\n", unmapped);
    }

    test_vmm_page_table_reclamation();
    kprintf("VMM test complete.\n");
}
