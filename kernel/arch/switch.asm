BITS 64
global switch_to
section .text

switch_to:
    mov [rdi +   0], r15
    mov [rdi +   8], r14
    mov [rdi +  16], r13
    mov [rdi +  24], r12
    mov [rdi +  32], r11
    mov [rdi +  40], r10
    mov [rdi +  48], r9
    mov [rdi +  56], r8
    mov [rdi +  64], rbp
    mov [rdi +  72], rdi
    mov [rdi +  80], rsi
    mov [rdi +  88], rdx
    mov [rdi +  96], rcx
    mov [rdi + 104], rbx
    mov [rdi + 112], rax

    ; Saved rip = return address
    mov rax, [rsp]
    mov [rdi + 120], rax

    pushfq
    pop rax
    mov [rdi + 128], rax

    lea rax, [rsp + 8]
    mov [rdi + 136], rax

    mov rsp, [rsi + 136]

    extern switch_target_pml4
    mov rax, [rel switch_target_pml4]
    test rax, rax
    jz .skip_cr3
    mov cr3, rax
    mov qword [rel switch_target_pml4], 0

.skip_cr3:

    ; Push the entry frame: rflags on top, rip below
    push qword [rsi + 120]
    push qword [rsi + 128]

    mov r15, [rsi +   0]
    mov r14, [rsi +   8]
    mov r13, [rsi +  16]
    mov r12, [rsi +  24]
    mov r11, [rsi +  32]
    mov r10, [rsi +  40]
    mov r9,  [rsi +  48]
    mov r8,  [rsi +  56]
    mov rbp, [rsi +  64]
    mov rdi, [rsi +  72]
    mov rdx, [rsi +  88]
    mov rcx, [rsi +  96]
    mov rbx, [rsi + 104]
    mov rax, [rsi + 112]

    mov rsi, [rsi +  80]

    popfq
    ret