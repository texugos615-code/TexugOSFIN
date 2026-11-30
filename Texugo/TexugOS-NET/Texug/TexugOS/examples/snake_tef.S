.section .text
.code32
.global _start
_start:
    movl $9, %eax
    int $0x80
.loop:
    movl $5, %eax
    movl $8, %ebx
    movl $8, %ecx
    movl $168, %edx
    movl $112, %esi
    movl $0, %edi
    int $0x80
    movl $5, %eax
    movl $16, %ebx
    movl $16, %ecx
    movl $152, %edx
    movl $96, %esi
    movl $8, %edi
    int $0x80
    movl $5, %eax
    movl $24, %ebx
    movl $24, %ecx
    movl $16, %edx
    movl $16, %esi
    movl $10, %edi
    int $0x80
    movl $5, %eax
    movl $40, %ebx
    movl $24, %ecx
    movl $16, %edx
    movl $16, %esi
    movl $2, %edi
    int $0x80
    movl $5, %eax
    movl $56, %ebx
    movl $24, %ecx
    movl $16, %edx
    movl $16, %esi
    movl $2, %edi
    int $0x80
    movl $5, %eax
    movl $72, %ebx
    movl $24, %ecx
    movl $16, %edx
    movl $16, %esi
    movl $12, %edi
    int $0x80
    movl $6, %eax
    movl $8, %ebx
    movl $0, %ecx
    leal .title, %edx
    movl $15, %esi
    int $0x80
    movl $7, %eax
    int $0x80
    testl %eax, %eax
    jz .exit
    movl $4, %eax
    int $0x80
    cmpl $27, %eax
    je .exit
    jmp .loop
.exit:
    movl $2, %eax
    xorl %ebx, %ebx
    int $0x80
.title:
    .asciz "SNAKE"
