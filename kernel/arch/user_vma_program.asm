BITS 64

section .user_vma_program
global user_vma_program_start
global user_vma_program_end

user_vma_program_start:
    ; mmap(NULL, 4096, PROT_READ | PROT_WRITE,
    ;      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0)
    mov rax, 23
    xor rdi, rdi
    mov rsi, 4096
    mov rdx, 3
    mov r10, 0x22
    mov r8, -1
    xor r9, r9
    syscall

    ; Failure returns -1.
    cmp rax, -1
    je .fail_mmap

    ; Preserve the returned mapping address.
    mov r12, rax

    ; Anonymous memory must initially be zero-filled.
    cmp byte [r12], 0
    jne .fail_zero

    ; Write and verify a test value.
    mov byte [r12], 0x5A
    cmp byte [r12], 0x5A
    jne .fail_rw

    ; munmap(mapping, 4096)
    mov rax, 24
    mov rdi, r12
    mov rsi, 4096
    syscall

    test rax, rax
    jne .fail_munmap

    ; Success.
    xor rdi, rdi
    jmp .exit

.fail_mmap:
    mov rdi, 1
    jmp .exit

.fail_zero:
    mov rdi, 2
    jmp .exit

.fail_rw:
    mov rdi, 3
    jmp .exit

.fail_munmap:
    mov rdi, 4

.exit:
    mov rax, 0
    syscall
    ud2

user_vma_program_end:
