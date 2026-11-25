#ifndef SYSCALL_H
#define SYSCALL_H

#include "types.h"
#include "syscall_regs.h"
#include <craftyos/syscall.h>

void syscall_init(void);
void syscall_handler(uint64_t sysno, struct syscall_regs *regs);
void syscall_dump_msrs(void);


#endif