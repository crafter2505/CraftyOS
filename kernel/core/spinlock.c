#include "spinlock.h"

irq_flags_t spin_lock_irqsave(struct spinlock *lock) {
    irq_flags_t flags;
    __asm__ volatile ("pushfq; popq %0; cli"
                    : "=r"(flags)
                    :
                    : "memory");
    while (__atomic_exchange_n(&lock->value, 1, __ATOMIC_ACQUIRE)) {
        __asm__ volatile ("pause" : : : "memory");
    }
    return flags;
}

void spin_unlock_irqrestore(struct spinlock *lock, irq_flags_t flags) {
    __atomic_store_n(&lock->value, 0, __ATOMIC_RELEASE);
    if (flags & 0x200) {
        __asm__ volatile ("sti" : : : "memory");
    }
}