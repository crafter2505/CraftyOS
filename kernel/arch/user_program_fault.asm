BITS 64

section .user_fault_program
global _user_fault_program_start
global _user_fault_program_end

_user_fault_program_start:
    ; Copy a small exit program onto the writable, NX stack.
    lea rsi, [rel payload]
    lea rdi, [rsp - 16]
    mov rcx, payload_len
    rep movsb

    ; Attempt to execute the stack copy.
    lea rax, [rsp - 16]
    jmp rax

payload:
    db 0xB8, 0x00, 0x00, 0x00, 0x00  ; mov eax, 0 (SYS_exit)
    db 0x31, 0xFF                    ; xor edi, edi
    db 0x0F, 0x05                    ; syscall
    db 0x0F, 0x0B                    ; ud2 if syscall unexpectedly returns
payload_len equ $ - payload

_user_fault_program_end: