#ifndef SPINLOCK_H
#define SPINLOCK_H

#include "types.h"

struct spinlock {
    uint32_t value;
};

typedef uint64_t irq_flags_t;

#define SPINLOCK_INITIALIZER { 0 }

irq_flags_t spin_lock_irqsave(struct spinlock *lock);
void spin_unlock_irqrestore(struct spinlock *lock, irq_flags_t flags);

#endif