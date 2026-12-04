#ifndef TESTS_H
#define TESTS_H

void test_paging(void);
void test_buddy(void);
void test_kmalloc(void);
void test_thread(void);
void test_switch(void);
void test_sched(void);
void test_block(void);
void test_stress(void);
void test_fairness(void);
void test_sleep_accuracy(void);
void test_wake_order(void);
void test_vmm(void);
void test_syscall(void);
void test_userspace_mem(void);
void test_ring3(void);
void test_user_fault(void);
void test_isolation(void);
void test_process_lifecycle(void);
void test_ahci(void);
void test_vfs(void);
void test_vfs_permissions(void);
void test_vfs_open_readdir(void);
void test_fat32(void);
void test_file_syscalls(void);
void test_wait(void);
void test_vfs_setattr(void);
void test_vma(void);
void test_ring3_vma_syscalls(void);

void run_all_tests(void);

#endif
