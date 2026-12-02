#include "tests.h"
#include "userspace.h"
#include "thread.h"
#include "sched.h"
#include "kprintf.h"
#include "vmm.h"

extern uint8_t _user_fault_program_start[];
extern uint8_t _user_fault_program_end[];

static void user_fault_thread(void *arg) {
    (void)arg;

    userspace_run_program(
        _user_fault_program_start,
        _user_fault_program_end - _user_fault_program_start);

    kprintf("  [nx-test] FAIL: user program returned without the NX fault\n");
    thread_exit();
}

void test_user_fault(void) {
    kprintf("\n=== user NX fault test ===\n");

    if (!vmm_nx_enabled()) {
        kprintf("  SKIP: CPU/kernel does not have NX enabled\n");
        return;
    }

    struct thread *t = thread_create("nx-test", user_fault_thread, 0);
    if (!t) {
        kprintf("  FAIL: could not create thread\n");
        return;
    }
    sched_add(t);

    int spins = 0;
    while (t->state != THREAD_TERMINATED && spins < 1000) {
        yield();
        spins++;
    }

    uint64_t stack_base = USER_STACK_TOP - USER_STACK_SIZE;
    uint64_t err = t->last_user_fault_error;
    int expected_nx_fault =
        t->last_user_fault_vector == 14 &&
        (err & 0x15) == 0x15 &&
        (err & 0x0A) == 0 &&
        t->last_user_fault_addr >= stack_base &&
        t->last_user_fault_addr < USER_STACK_TOP;

    if (expected_nx_fault) {
        kprintf("  PASS: execution from the NX stack was blocked\n");
    } else if (t->state == THREAD_TERMINATED) {
        kprintf("  FAIL: unexpected user fault vector=%d error=0x%x addr=0x%x\n",
                t->last_user_fault_vector,
                t->last_user_fault_error,
                t->last_user_fault_addr);
    } else {
        kprintf("  FAIL: NX test did not fault before timeout\n");
    }
}