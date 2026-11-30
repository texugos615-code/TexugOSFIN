# Estagio 1 (MBR): carrega o TBS (menu, estagio 2) do LBA 513 para 0000:8000
# e salta para ele com DL = drive de boot. Se o TBS nao estiver presente
# (assinatura "TBS2" em 0000:8004 ausente), carrega o payload diretamente
# (LBA 1..512 em 1000:0000), como antes.
#
# Leitura: BIOS LBA estendida (INT 13h AH=42h, 32 setores por vez) com
# fallback para CHS (INT 13h AH=02h, 1 setor por vez).

.set TBS_LBA,      513
.set TBS_SECTORS,  32
.set TBS_SEGMENT,  0x0800
.set PAYLOAD_SECTORS, 512

.section .text
.code16
.global _start

_start:
    ljmp $0x0000, $boot_entry

boot_entry:
    cli
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $0x7c00, %sp
    cld
    movw $0x7c00, %si
    movw $0x5500, %di
    movw $256, %cx
    rep movsw
    sti

    movb %dl, boot_drive
    movb %dl, 0x5400
    movw $boot_message, %si
    call print_string

    movb boot_drive, %dl
    movw $0x55aa, %bx
    movb $0x41, %ah
    int $0x13
    jc 1f
    cmpw $0xaa55, %bx
    jne 1f
    testw $1, %cx
    jz 1f
    movb $0, use_chs
    jmp 2f
1:  movb $1, use_chs
2:

    # --- tenta o TBS ---
    movw $TBS_LBA, current_lba
    movw $TBS_SECTORS, sectors_left
    movw $TBS_SEGMENT, destination_segment
    call read_sectors
    cmpw $0x4254, 0x8004            # "TB"
    jne load_payload
    cmpw $0x3253, 0x8006            # "S2"
    jne load_payload
    movb boot_drive, %dl
    ljmp $0x0000, $0x8000

load_payload:
    movw $1, current_lba
    movw $PAYLOAD_SECTORS, sectors_left
    movw $0x1000, destination_segment
    call read_sectors
    movb boot_drive, %dl
    ljmp $0x1000, $0x0000

# -------------------------------------------------------------------------
# read_sectors: le sectors_left setores (multiplo de 32) a partir de
# current_lba para destination_segment:0000, avancando os tres valores.
# -------------------------------------------------------------------------
read_sectors:
    cmpw $0, sectors_left
    je rs_done
    cmpb $0, use_chs
    jne rs_chs

    movw destination_segment, %ax
    movw %ax, disk_packet + 6
    movw current_lba, %ax
    movw %ax, disk_packet + 8
    movb boot_drive, %dl
    movw $disk_packet, %si
    movb $0x42, %ah
    int $0x13
    jnc rs_edd_ok
    movb $1, use_chs                # LBA estendida falhou: usa CHS
    jmp read_sectors
rs_edd_ok:
    addw $32, current_lba
    addw $0x0400, destination_segment
    subw $32, sectors_left
    jmp read_sectors

rs_chs:
    cmpw $0, heads_per_cylinder
    jne rs_chs_sector
    movb boot_drive, %dl
    movb $0x08, %ah
    int $0x13
    jc disk_error
    xorw %ax, %ax
    movw %ax, %es                   # AH=08h pode alterar ES:DI
    andb $0x3f, %cl
    jz disk_error
    xorb %ch, %ch
    movw %cx, sectors_per_track
    xorw %ax, %ax
    movb %dh, %al
    incw %ax
    movw %ax, heads_per_cylinder
rs_chs_sector:
    movw current_lba, %ax
    xorw %dx, %dx
    divw sectors_per_track
    movb %dl, %cl
    incb %cl                        # setor (base 1)
    xorw %dx, %dx
    divw heads_per_cylinder
    movb %dl, %dh                   # cabeca
    movb %al, %ch                   # cilindro (baixo)
    shlb $6, %ah
    orb %ah, %cl                    # cilindro (bits 8-9)
    movb boot_drive, %dl
    movw destination_segment, %bx
    movw %bx, %es
    xorw %bx, %bx
    movw $0x0201, %ax
    int $0x13
    pushf
    xorw %ax, %ax
    movw %ax, %es
    popf
    jc disk_error
rs_chs_ok:
    incw current_lba
    addw $0x0020, destination_segment
    decw sectors_left
    jnz rs_chs_sector
    # sectors_left chegou a zero; contadores ficam coerentes
rs_done:
    ret

disk_error:
    movw $disk_message, %si
    call print_string
halt:
    cli
    hlt
    jmp halt

print_string:
    lodsb
    testb %al, %al
    jz print_done
    movb $0x0e, %ah
    movw $0x0007, %bx
    int $0x10
    jmp print_string
print_done:
    ret

boot_message:
    .asciz "TexugOS: BIOS boot\r\n"
disk_message:
    .asciz "TexugOS: payload read failed\r\n"

.align 4
boot_drive:
    .byte 0
use_chs:
    .byte 0

disk_packet:
    .byte 0x10, 0x00
    .word 32
    .word 0x0000
    .word 0x0000
    .quad 0
sectors_per_track:
    .word 0
heads_per_cylinder:
    .word 0
current_lba:
    .word 0
sectors_left:
    .word 0
destination_segment:
    .word 0

.org 510
.word 0xaa55