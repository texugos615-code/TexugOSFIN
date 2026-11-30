.section .text
.code32
.global _start
_start:
.loop:
	movl $9, %eax
	int $0x80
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
	movl $16, %edx
	movl $16, %esi
	movl $12, %edi
	int $0x80
	movl $5, %eax
	movl $32, %ebx
	movl $16, %ecx
	movl $16, %edx
	movl $16, %esi
	movl $11, %edi
	int $0x80
	movl $5, %eax
	movl $48, %ebx
	movl $16, %ecx
	movl $16, %edx
	movl $16, %esi
	movl $14, %edi
	int $0x80
	movl $5, %eax
	movl $32, %ebx
	movl $32, %ecx
	movl $16, %edx
	movl $16, %esi
	movl $10, %edi
	int $0x80
	movl $6, %eax
	movl $8, %ebx
	movl $0, %ecx
	leal .title, %edx
	addl $0x80000000, %edx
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
	.asciz "TETRIS"
