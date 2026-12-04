BITS 64

global _start
extern kernel_main

%define DIRECT_MAP_BASE 0xFFFF800000000000

section .text

_start:
    mov rax, DIRECT_MAP_BASE
    add rsp, rax

    and rsp, -16

    call kernel_main

.hang:
    cli
    hlt
    jmp .hang
