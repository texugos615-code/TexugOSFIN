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
	movl $64, %ebx
	movl $40, %ecx
	movl $24, %edx
	movl $24, %esi
	movl $10, %edi
	int $0x80
	movl $5, %eax
	movl $24, %ebx
	movl $72, %ecx
	movl $24, %edx
	movl $24, %esi
	movl $12, %edi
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
	.asciz "ARENA"
