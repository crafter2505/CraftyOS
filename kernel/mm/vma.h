#ifndef VMA_H
#define VMA_H

#include "types.h"

struct process;

#define VMA_ANONYMOUS 0x1
#define VMA_ELF       0x2
#define VMA_STACK     0x4

struct vm_area {
    uint64_t start;
    uint64_t end;
    uint32_t prot;
    uint32_t flags;
    struct vm_area *next;
};

int vma_mmap(struct process *process, uint64_t hint, uint64_t length, uint32_t prot, uint32_t flags, uint64_t *mapped_addr);
int vma_munmap(struct process *process, uint64_t addr, uint64_t length);
void vma_unmap_all(struct process *process);
void vma_destroy_all(struct process *process);
int vma_register_region(struct process *process, uint64_t start, uint64_t length, uint32_t prot, uint32_t kind);
int vma_clone_all(struct process *parent, struct process *child);

#endif
