# TBS - TexugOS Boot System
# Estagio 2: menu interativo (estilo GRUB) em modo real BIOS.
#
# Carregado pelo estagio 1 em 0000:8000. Mostra o menu de boot, permite editar
# os parametros, abre uma linha de comando propria, testa a memoria, lista o
# hardware e, por fim, carrega o payload do TexugOS (LBA 1..512) em
# 1000:0000 e salta para ele.
#
# Entrega ao kernel (bloco de boot em 0x5800):
#   +0  "TBS1"   assinatura
#   +4  u8       versao do protocolo (0x10)
#   +5  u8       drive BIOS de boot
#   +6  u8       indice da entrada escolhida (0xFF = linha de comando)
#   +8  asciz    parametros (ate 119 caracteres)
#
# Este arquivo e UTF-8; tools/tbs_cp437.py converte para CP437 (fonte VGA).

.intel_syntax noprefix
.code16

.ifndef TBS_TIMEOUT
.set TBS_TIMEOUT, 5
.endif
.ifndef TBS_DEFAULT
.set TBS_DEFAULT, 0
.endif

.set E820_BUF,   0x6000
.set E820_MAX,   32
.set EDIT_BUF,   0x6400
.set CLI_BUF,    0x6480
.set DISK_BUF,   0x6500
.set CMD_MAX,    70
.set BOOTINFO,   0x5800
.set KSEG,       0x1000
.set KLBA,       1
.set KSECTORS,   512

.set N_ENTRIES,  9
.set ACT_BOOT,    0
.set ACT_CHAIN,   1
.set ACT_MEMTEST, 2
.set ACT_HWINFO,  3
.set ACT_CLI,     4
.set ACT_REBOOT,  5
.set ACT_OFF,     6

.section .text
.global tbs_start

tbs_start:
    jmp tbs_main
    .org 4
    .ascii "TBS2"

# =========================================================================
#  Inicio
# =========================================================================
tbs_main:
    mov [v_drive], dl
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7c00
    sti
    cld

    call a20_enable
    call detect_disk
    call e820_collect

    mov ax, 0x0003              # modo texto 80x25
    int 0x10
    call cursor_off
    xor al, al
    call apply_theme
    mov byte ptr [v_sel], TBS_DEFAULT

.if TBS_TIMEOUT == 0
    test byte ptr [0x417], 3    # Shift pressionado? mostra o menu
    jnz menu_start
    jmp run_entry
.endif

menu_start:
    mov byte ptr [cd_active], 0
.if TBS_TIMEOUT > 0
    mov byte ptr [cd_active], 1
    mov byte ptr [cd_left], TBS_TIMEOUT
    call tick_init
.endif
menu_redraw:
    mov sp, 0x7c00
    call draw_menu

menu_loop:
    mov ah, 1
    int 0x16
    jnz ml_key
    cmp byte ptr [cd_active], 0
    je ml_idle
    call tick_update
    jc run_entry
ml_idle:
    hlt
    jmp menu_loop

ml_key:
    xor ah, ah
    int 0x16
    cmp byte ptr [cd_active], 0
    je 1f
    mov byte ptr [cd_active], 0
    push ax
    call draw_countdown
    pop ax
1:  cmp al, 0x0d
    je run_entry
    cmp ah, 0x48
    je ml_up
    cmp ah, 0x50
    je ml_down
    cmp ah, 0x47
    je ml_home
    cmp ah, 0x4f
    je ml_end
    cmp al, 'e'
    je ml_edit
    cmp al, 'E'
    je ml_edit
    cmp al, 'c'
    je ml_cmdline
    cmp al, 'C'
    je ml_cmdline
    cmp al, 't'
    je ml_theme
    cmp al, 'T'
    je ml_theme
    cmp al, '1'
    jb menu_loop
    cmp al, '0' + N_ENTRIES
    ja menu_loop
    sub al, '1'
    mov [v_sel], al
    jmp menu_redraw

ml_up:
    mov al, [v_sel]
    test al, al
    jnz 1f
    mov al, N_ENTRIES
1:  dec al
    mov [v_sel], al
    jmp menu_redraw

ml_down:
    mov al, [v_sel]
    inc al
    cmp al, N_ENTRIES
    jb 1f
    xor al, al
1:  mov [v_sel], al
    jmp menu_redraw

ml_home:
    mov byte ptr [v_sel], 0
    jmp menu_redraw

ml_end:
    mov byte ptr [v_sel], N_ENTRIES - 1
    jmp menu_redraw

ml_theme:
    mov al, [v_theme]
    inc al
    and al, 3
    call apply_theme
    jmp menu_redraw

ml_edit:
    movzx bx, byte ptr [v_sel]
    shl bx, 3
    cmp word ptr [entries + bx + 4], 0
    je menu_loop                # entrada sem parametros
    call edit_params
    jmp menu_redraw

ml_cmdline:
    call cmdline
    jmp menu_redraw

# =========================================================================
#  Execucao da entrada selecionada
# =========================================================================
run_entry:
    mov sp, 0x7c00
    movzx bx, byte ptr [v_sel]
    shl bx, 3
    mov al, [entries + bx + 2]          # acao
    mov dl, [entries + bx + 3]          # argumento
    mov si, [entries + bx + 4]          # parametros
    cmp al, ACT_BOOT
    je re_boot
    cmp al, ACT_CHAIN
    je re_chain
    cmp al, ACT_MEMTEST
    je re_memtest
    cmp al, ACT_HWINFO
    je re_hwinfo
    cmp al, ACT_CLI
    je re_cli
    cmp al, ACT_REBOOT
    je re_reboot
    cmp al, ACT_OFF
    je re_off
    jmp menu_redraw

re_boot:
    mov al, [v_sel]
    call do_boot                        # so volta em caso de falha
    jmp menu_redraw
re_chain:
    call chain_target                   # dl = drive alvo
    call do_chain
    jmp menu_redraw
re_memtest:
    call memtest
    jmp menu_redraw
re_hwinfo:
    call hwinfo
    jmp menu_redraw
re_cli:
    call cmdline
    jmp menu_redraw
re_reboot:
    call do_reboot
    jmp menu_redraw
re_off:
    call do_poweroff
    jmp menu_redraw

# chain_target: dl = argumento da entrada (0 = automatico) -> dl = drive
chain_target:
    test dl, dl
    jnz 2f
    mov dl, 0x80
    cmp byte ptr [v_drive], 0x80
    jne 2f
    mov dl, 0x81
2:  ret

# =========================================================================
#  Video: texto direto em B800:0000
# =========================================================================
.set BOX_TL, 0xC9
.set BOX_TR, 0xBB
.set BOX_BL, 0xC8
.set BOX_BR, 0xBC
.set BOX_H,  0xCD
.set BOX_V,  0xBA
.set BLOCK,  0xDB

cursor_off:
    push ax
    push cx
    mov ah, 1
    mov cx, 0x2000
    int 0x10
    pop cx
    pop ax
    ret

cursor_on:
    push ax
    push cx
    mov ah, 1
    mov cx, 0x0607
    int 0x10
    pop cx
    pop ax
    ret

sync_cursor:
    pusha
    mov ah, 2
    xor bh, bh
    mov dh, [v_row]
    mov dl, [v_col]
    int 0x10
    popa
    ret

# apply_theme: al = tema (0..3)
apply_theme:
    pusha
    and al, 3
    mov [v_theme], al
    xor ah, ah
    mov bx, ax
    shl bx, 2
    add bx, ax                          # bx = tema * 5
    mov al, [themes + bx]
    mov [a_norm], al
    mov al, [themes + bx + 1]
    mov [a_sel], al
    mov al, [themes + bx + 2]
    mov [a_frame], al
    mov al, [themes + bx + 3]
    mov [a_title], al
    mov al, [themes + bx + 4]
    mov [a_dim], al
    mov al, [a_norm]
    mov [v_attr], al
    popa
    ret

cls:
    pusha
    push es
    mov ax, 0xb800
    mov es, ax
    xor di, di
    mov cx, 2000
    mov al, 0x20
    mov ah, [a_norm]
    cld
    rep stosw
    pop es
    mov al, [a_norm]
    mov [v_attr], al
    mov word ptr [v_row], 0             # v_row e v_col
    popa
    ret

gotoxy:                                 # dh = linha, dl = coluna
    mov [v_row], dh
    mov [v_col], dl
    ret

scroll_up:
    pusha
    mov ax, 0x0601
    mov bh, [v_attr]
    xor cx, cx
    mov dx, 0x184f
    int 0x10
    popa
    ret

# putc: al = caractere (10 = nova linha), usa v_attr
putc:
    pusha
    push fs
    cmp al, 10
    je pc_nl
    mov bx, 0xb800
    mov fs, bx
    movzx bx, byte ptr [v_row]
    imul bx, bx, 80
    movzx dx, byte ptr [v_col]
    add bx, dx
    shl bx, 1
    mov ah, [v_attr]
    mov fs:[bx], ax
    inc byte ptr [v_col]
    cmp byte ptr [v_col], 80
    jb pc_out
pc_nl:
    mov byte ptr [v_col], 0
    inc byte ptr [v_row]
    cmp byte ptr [v_row], 25
    jb pc_out
    mov byte ptr [v_row], 24
    call scroll_up
pc_out:
    pop fs
    popa
    ret

nl:
    push ax
    mov al, 10
    call putc
    pop ax
    ret

puts:                                   # si = asciz
    push ax
    push si
    cld
1:  lodsb
    test al, al
    jz 2f
    call putc
    jmp 1b
2:  pop si
    pop ax
    ret

puts_max:                               # si = asciz, cx = maximo de caracteres
    push ax
    push cx
    push si
    cld
1:  test cx, cx
    jz 2f
    lodsb
    test al, al
    jz 2f
    call putc
    dec cx
    jmp 1b
2:  pop si
    pop cx
    pop ax
    ret

putc_n:                                 # al = caractere, cx = repeticoes
    push cx
1:  test cx, cx
    jz 2f
    call putc
    dec cx
    jmp 1b
2:  pop cx
    ret

pad_to:                                 # preenche com espacos ate a coluna dl
    push ax
1:  cmp [v_col], dl
    jae 2f
    mov al, 0x20
    call putc
    jmp 1b
2:  pop ax
    ret

# draw_box: dh = linha, dl = coluna, ch = altura, cl = largura
draw_box:
    pusha
    mov [box_r], dh
    mov [box_c], dl
    mov [box_h], ch
    mov [box_w], cl
    mov al, [a_frame]
    mov [v_attr], al
    mov dh, [box_r]
    mov dl, [box_c]
    call gotoxy
    mov al, BOX_TL
    call putc
    mov al, BOX_H
    movzx cx, byte ptr [box_w]
    sub cx, 2
    call putc_n
    mov al, BOX_TR
    call putc
    mov cl, [box_h]
    sub cl, 2
    mov [box_n], cl
1:  cmp byte ptr [box_n], 0
    je 2f
    inc byte ptr [box_r]
    mov dh, [box_r]
    mov dl, [box_c]
    call gotoxy
    mov al, BOX_V
    call putc
    mov dl, [box_c]
    add dl, [box_w]
    dec dl
    call gotoxy
    mov al, BOX_V
    call putc
    dec byte ptr [box_n]
    jmp 1b
2:  inc byte ptr [box_r]
    mov dh, [box_r]
    mov dl, [box_c]
    call gotoxy
    mov al, BOX_BL
    call putc
    mov al, BOX_H
    movzx cx, byte ptr [box_w]
    sub cx, 2
    call putc_n
    mov al, BOX_BR
    call putc
    popa
    ret

# ---- numeros --------------------------------------------------------------
hexnib:
    and al, 0x0f
    add al, '0'
    cmp al, '9'
    jbe 1f
    add al, 7
1:  jmp putc

print_hex8:
    push ax
    shr al, 4
    call hexnib
    pop ax
    push ax
    call hexnib
    pop ax
    ret

print_hex16:
    push ax
    mov al, ah
    call print_hex8
    pop ax
    call print_hex8
    ret

print_hex32:
    push eax
    shr eax, 16
    call print_hex16
    pop eax
    call print_hex16
    ret

print_dec:                              # eax = valor
    pushad
    mov ebx, 10
    xor cx, cx
1:  xor edx, edx
    div ebx
    push dx
    inc cx
    test eax, eax
    jnz 1b
2:  pop ax
    add al, '0'
    call putc
    loop 2b
    popad
    ret

wait_key:
    xor ah, ah
    int 0x16
    ret

# ---- strings ----------------------------------------------------------------
copy_str:                               # si = origem, di = destino, cx = maximo
    push ax
    push cx
    push si
    push di
    cld
1:  test cx, cx
    jz 2f
    lodsb
    test al, al
    jz 2f
    stosb
    dec cx
    jmp 1b
2:  xor al, al
    stosb
    pop di
    pop si
    pop cx
    pop ax
    ret

streq:                                  # ZF = 1 se [si] == [bx]
    push ax
    push si
    push bx
1:  mov al, [si]
    cmp al, [bx]
    jne 2f
    test al, al
    jz 2f
    inc si
    inc bx
    jmp 1b
2:  pop bx
    pop si
    pop ax
    ret

# parse_hex: si = texto -> eax = valor, CF = 1 se nao houver digitos
parse_hex:
    push ebx
    push edx
1:  cmp byte ptr [si], 0x20
    jne 2f
    inc si
    jmp 1b
2:  cmp byte ptr [si], '0'
    jne 3f
    mov al, [si + 1]
    or al, 0x20
    cmp al, 'x'
    jne 3f
    add si, 2
3:  xor eax, eax
    xor dl, dl                          # digitos lidos
4:  xor bx, bx
    mov bl, [si]
    cmp bl, '0'
    jb 7f
    cmp bl, '9'
    jbe 5f
    or bl, 0x20
    cmp bl, 'a'
    jb 7f
    cmp bl, 'f'
    ja 7f
    sub bl, 'a' - 10
    jmp 6f
5:  sub bl, '0'
6:  shl eax, 4
    movzx ebx, bl
    add eax, ebx
    inc dl
    inc si
    jmp 4b
7:  test dl, dl
    jz 8f
    clc
    jmp 9f
8:  stc
9:  pop edx
    pop ebx
    ret

# =========================================================================
#  Menu
# =========================================================================
draw_menu:
    pusha
    call cls
    mov al, [a_title]
    mov [v_attr], al
    mov dh, 1
    mov dl, 25
    call gotoxy
    mov si, offset s_title
    call puts
    mov dh, 3
    mov dl, 8
    mov ch, N_ENTRIES + 2
    mov cl, 64
    call draw_box

    mov byte ptr [dm_i], 0
dm_loop:
    movzx bx, byte ptr [dm_i]
    mov al, [a_norm]
    cmp bl, [v_sel]
    jne 1f
    mov al, [a_sel]
1:  mov [v_attr], al
    mov dh, 4
    add dh, bl
    mov dl, 9
    call gotoxy
    mov al, 0x20
    cmp bl, [v_sel]
    jne 2f
    mov al, 0x10                        # seta de selecao
2:  call putc
    mov al, 0x20
    call putc
    mov al, bl
    add al, '1'
    call putc
    mov al, '.'
    call putc
    mov al, 0x20
    call putc
    shl bx, 3
    mov si, [entries + bx]
    call puts
    mov dl, 71
    call pad_to
    inc byte ptr [dm_i]
    cmp byte ptr [dm_i], N_ENTRIES
    jb dm_loop

    mov al, [a_dim]
    mov [v_attr], al
    movzx bx, byte ptr [v_sel]
    shl bx, 3
    mov si, [entries + bx + 4]
    test si, si
    jz dm_noparam
    mov dh, 15
    mov dl, 9
    call gotoxy
    push si
    mov si, offset s_params
    call puts
    pop si
    mov cx, 57
    call puts_max
dm_noparam:
    mov al, [a_norm]
    mov [v_attr], al
    mov dh, 17
    mov dl, 9
    call gotoxy
    mov si, offset s_help1
    call puts
    mov dh, 18
    mov dl, 9
    call gotoxy
    mov si, offset s_help2
    call puts
    call draw_status
    call draw_countdown
    popa
    ret

draw_status:
    pusha
    mov al, [a_dim]
    mov [v_attr], al
    mov dh, 23
    mov dl, 9
    call gotoxy
    mov si, offset s_st1
    call puts
    mov al, [v_drive]
    call print_hex8
    mov al, 'h'
    call putc
    mov si, offset s_st2
    call puts
    mov eax, [v_ram_bytes]
    shr eax, 20
    call print_dec
    mov si, offset s_st3
    call puts
    mov si, offset s_nao
    cmp byte ptr [v_edd], 0
    je 1f
    mov si, offset s_sim
1:  call puts
    popa
    ret

draw_countdown:
    pusha
    mov dh, 20
    mov dl, 9
    call gotoxy
    mov al, [a_dim]
    mov [v_attr], al
    cmp byte ptr [cd_active], 0
    je 1f
    mov si, offset s_cd1
    call puts
    movzx eax, byte ptr [cd_left]
    call print_dec
    mov si, offset s_cd2
    call puts
1:  mov dl, 79
    call pad_to
    popa
    ret

tick_init:
    push eax
    mov eax, [0x46c]
    mov [v_tick], eax
    pop eax
    ret

# tick_update: CF = 1 quando a contagem regressiva chegou a zero
tick_update:
    push eax
    mov eax, [0x46c]
    sub eax, [v_tick]
    cmp eax, 18
    jb 1f
    mov eax, [0x46c]
    mov [v_tick], eax
    dec byte ptr [cd_left]
    call draw_countdown
    cmp byte ptr [cd_left], 0
    jne 1f
    pop eax
    stc
    ret
1:  pop eax
    clc
    ret

# =========================================================================
#  Edicao de parametros
# =========================================================================
edit_params:
    pusha
    call cls
    mov al, [a_title]
    mov [v_attr], al
    mov dh, 1
    mov dl, 25
    call gotoxy
    mov si, offset s_title
    call puts
    mov al, [a_norm]
    mov [v_attr], al
    mov dh, 4
    mov dl, 2
    call gotoxy
    mov si, offset s_edit1
    call puts
    movzx bx, byte ptr [v_sel]
    shl bx, 3
    push word ptr [entries + bx + 4]
    mov si, [entries + bx]
    call puts
    mov dh, 6
    mov dl, 2
    call gotoxy
    mov si, offset s_edit2
    call puts
    mov dh, 7
    mov dl, 2
    call gotoxy
    mov si, offset s_edit3
    call puts
    pop si                              # slot de parametros
    push si
    mov di, EDIT_BUF
    mov cx, 119
    call copy_str
    mov dh, 10
    mov dl, 2
    call gotoxy
    mov al, [a_title]
    mov [v_attr], al
    mov al, '>'
    call putc
    mov al, [a_norm]
    mov [v_attr], al
    mov al, 0x20
    call putc
    mov di, EDIT_BUF
    mov cx, 119
    call readline
    pop di                              # slot
    jc 1f                               # Esc: descarta
    mov si, EDIT_BUF
    mov cx, 119
    call copy_str
1:  popa
    ret

# readline: di = buffer, cx = maximo. Comeca em (v_row, v_col).
# Retorna CF = 1 se Esc; senao ax = tamanho.
readline:
    push bx
    push cx
    push dx
    push si
    push di
    mov [rl_buf], di
    mov [rl_max], cx
    mov al, [v_row]
    mov [rl_row], al
    mov al, [v_col]
    mov [rl_col], al
    xor bx, bx
1:  cmp byte ptr [di + bx], 0
    je 2f
    inc bx
    jmp 1b
2:  mov [rl_len], bx
    call cursor_on
    call rl_redraw
rl_key:
    xor ah, ah
    int 0x16
    cmp al, 0x0d
    je rl_enter
    cmp al, 0x1b
    je rl_esc
    cmp al, 0x08
    je rl_bs
    cmp al, 0x15
    je rl_clr
    cmp al, 0x20
    jb rl_key
    cmp al, 0x7e
    ja rl_key
    mov bx, [rl_len]
    cmp bx, [rl_max]
    jae rl_key
    mov di, [rl_buf]
    mov [di + bx], al
    mov byte ptr [di + bx + 1], 0
    inc bx
    mov [rl_len], bx
    call rl_redraw
    jmp rl_key
rl_bs:
    mov bx, [rl_len]
    test bx, bx
    jz rl_key
    dec bx
    mov [rl_len], bx
    mov di, [rl_buf]
    mov byte ptr [di + bx], 0
    call rl_redraw
    jmp rl_key
rl_clr:
    mov di, [rl_buf]
    mov byte ptr [di], 0
    mov word ptr [rl_len], 0
    call rl_redraw
    jmp rl_key
rl_enter:
    call rl_cursor_pos
    mov al, 10
    call putc
    call cursor_off
    mov ax, [rl_len]
    clc
    jmp rl_ret
rl_esc:
    call cursor_off
    stc
rl_ret:
    pop di
    pop si
    pop dx
    pop cx
    pop bx
    ret

rl_redraw:
    pusha
    mov dh, [rl_row]
    mov dl, [rl_col]
    call gotoxy
    mov si, [rl_buf]
    mov cx, [rl_len]
    call puts_max
    mov cx, [rl_max]
    inc cx
    sub cx, [rl_len]
    mov al, 0x20
    call putc_n
    call rl_cursor_pos
    call sync_cursor
    popa
    ret

rl_cursor_pos:                          # v_row/v_col = inicio + tamanho
    push ax
    push bx
    push dx
    mov ax, [rl_len]
    movzx dx, byte ptr [rl_col]
    add ax, dx
    xor dx, dx
    mov bx, 80
    div bx
    add al, [rl_row]
    mov [v_row], al
    mov [v_col], dl
    pop dx
    pop bx
    pop ax
    ret

# =========================================================================
#  Linha de comando
# =========================================================================
cmdline:
    pusha
    call cls
    mov al, [a_title]
    mov [v_attr], al
    mov si, offset s_cli1
    call puts
    mov al, [a_norm]
    mov [v_attr], al
    call nl
cl_loop:
    mov al, [a_title]
    mov [v_attr], al
    mov si, offset s_prompt
    call puts
    mov al, [a_norm]
    mov [v_attr], al
    mov di, CLI_BUF
    mov byte ptr [di], 0
    mov cx, CMD_MAX
    call readline
    jc cl_loop
    call cmd_exec
    jnc cl_loop
    popa
    ret

# cmd_exec: executa CLI_BUF. CF = 1 -> sair da linha de comando
cmd_exec:
    mov si, CLI_BUF
1:  cmp byte ptr [si], 0x20
    jne 2f
    inc si
    jmp 1b
2:  cmp byte ptr [si], 0
    jne 3f
    clc
    ret
3:  mov [cmd_ptr], si
    mov bx, si
ce_word:
    mov al, [bx]
    test al, al
    jz ce_end
    cmp al, 0x20
    je ce_end
    cmp al, 'A'
    jb 4f
    cmp al, 'Z'
    ja 4f
    add al, 0x20
    mov [bx], al
4:  inc bx
    jmp ce_word
ce_end:
    mov al, [bx]
    mov byte ptr [bx], 0
    test al, al
    jz 5f
    inc bx
5:  cmp byte ptr [bx], 0x20
    jne 6f
    inc bx
    jmp 5b
6:  mov [cmd_args], bx
    mov di, offset cmd_table
7:  mov si, [di]
    test si, si
    jz ce_unknown
    mov bx, [cmd_ptr]
    call streq
    je 8f
    add di, 4
    jmp 7b
8:  mov si, [cmd_args]
    call word ptr [di + 2]
    ret
ce_unknown:
    mov si, offset s_unknown
    call puts
    mov si, [cmd_ptr]
    call puts
    call nl
    clc
    ret

# ---- comandos (si = argumentos; CF = 1 sai da linha de comando) -------------
cmd_help:
    mov si, offset s_clihelp
    call puts
    clc
    ret

cmd_exit:
    stc
    ret

cmd_version:
    mov si, offset s_title
    call puts
    call nl
    clc
    ret

cmd_clear:
    call cls
    clc
    ret

cmd_echo:
    call puts
    call nl
    clc
    ret

cmd_ls:
    mov byte ptr [dm_i], 0
1:  movzx bx, byte ptr [dm_i]
    mov al, bl
    add al, '1'
    call putc
    mov al, '.'
    call putc
    mov al, 0x20
    call putc
    shl bx, 3
    mov si, [entries + bx]
    call puts
    call nl
    inc byte ptr [dm_i]
    cmp byte ptr [dm_i], N_ENTRIES
    jb 1b
    clc
    ret

cmd_boot:                               # boot [parametros]
    mov di, EDIT_BUF
    mov cx, 119
    call copy_str
    mov si, EDIT_BUF
    mov al, 0xff
    call do_boot
    call cmd_redraw
    ret

cmd_chain:                              # chain [drive em hexadecimal]
    call parse_hex
    jc 1f
    mov dl, al
    jmp 2f
1:  xor dl, dl
    call chain_target
2:  call do_chain
    call cmd_redraw
    clc
    ret

cmd_redraw:                             # apos telas cheias: limpa e continua
    call cls
    clc
    ret

cmd_mem:
    call show_e820
    call cmd_redraw
    ret

cmd_hw:
    call hwinfo
    call cmd_redraw
    ret

cmd_memtest:
    call memtest
    call cmd_redraw
    ret

cmd_reboot:
    call do_reboot
    clc
    ret

cmd_off:
    call do_poweroff
    call cmd_redraw
    ret

cmd_theme:
    mov al, [si]
    cmp al, '0'
    jb 1f
    cmp al, '3'
    ja 1f
    sub al, '0'
    call apply_theme
    call cls
    clc
    ret
1:  mov si, offset s_theme
    call puts
    clc
    ret

cmd_dump:                               # dump LBA (hexadecimal)
    call parse_hex
    jc 9f
    mov word ptr [rd_off], DISK_BUF
    mov word ptr [rd_seg], 0
    mov cx, 1
    call disk_read
    jc 8f
    mov si, DISK_BUF
    mov byte ptr [dm_i], 0
1:  mov ax, si
    sub ax, DISK_BUF
    call print_hex16
    mov al, ':'
    call putc
    mov al, 0x20
    call putc
    mov cx, 16
    push si
2:  mov al, [si]
    call print_hex8
    mov al, 0x20
    call putc
    inc si
    loop 2b
    pop si
    mov cx, 16
3:  mov al, [si]
    cmp al, 0x20
    jb 4f
    cmp al, 0x7e
    jbe 5f
4:  mov al, '.'
5:  call putc
    inc si
    loop 3b
    call nl
    inc byte ptr [dm_i]
    cmp byte ptr [dm_i], 8
    jb 1b
    clc
    ret
8:  mov si, offset s_rderr
    call puts
    mov al, [v_err]
    call print_hex8
    call nl
    clc
    ret
9:  mov si, offset s_usage_dump
    call puts
    clc
    ret

# =========================================================================
#  A20, disco e mapa de memoria
# =========================================================================
# a20_check: CF = 1 se a linha A20 esta habilitada
a20_check:
    push ds
    push es
    push si
    push di
    push ax
    push bx
    xor ax, ax
    mov ds, ax
    dec ax
    mov es, ax                          # es = FFFF
    mov si, 0x0500
    mov di, 0x0510
    mov al, [si]
    mov ah, es:[di]
    push ax
    mov byte ptr [si], 0x00
    mov byte ptr es:[di], 0xff
    xor bl, bl
    cmp byte ptr [si], 0xff             # igual a 0xFF => enderecos "dobram"
    je 1f
    mov bl, 1
1:  pop ax
    mov [si], al
    mov es:[di], ah
    shr bl, 1                           # CF = bl & 1
    pop bx
    pop ax
    pop di
    pop si
    pop es
    pop ds
    ret

kbc_wait:
    in al, 0x64
    test al, 2
    jnz kbc_wait
    ret

a20_enable:
    push ax
    call a20_check
    jc a20_done
    mov ax, 0x2401                      # BIOS
    int 0x15
    call a20_check
    jc a20_done
    in al, 0x92                         # porta 92h (fast A20)
    test al, 2
    jnz 1f
    or al, 2
    and al, 0xfe
    out 0x92, al
1:  call a20_check
    jc a20_done
    call kbc_wait                       # controlador de teclado
    mov al, 0xd1
    out 0x64, al
    call kbc_wait
    mov al, 0xdf
    out 0x60, al
    call kbc_wait
a20_done:
    pop ax
    ret

detect_disk:
    pusha
    mov byte ptr [v_edd], 0
    mov dl, [v_drive]
    mov bx, 0x55aa
    mov ah, 0x41
    int 0x13
    jc 1f
    cmp bx, 0xaa55
    jne 1f
    test cl, 1
    jz 1f
    mov byte ptr [v_edd], 1
    mov word ptr [DISK_BUF], 0x1e
    mov si, DISK_BUF
    mov dl, [v_drive]
    mov ah, 0x48
    int 0x13
    jc 1f
    mov eax, [DISK_BUF + 16]
    mov [v_totsec], eax
1:  mov dl, [v_drive]
    mov ah, 8
    xor di, di
    int 0x13
    jc 2f
    movzx ax, cl
    and ax, 0x3f
    mov [v_spt], ax
    movzx ax, dh
    inc ax
    mov [v_heads], ax
    mov al, ch
    mov ah, cl
    shr ah, 6
    inc ax
    mov [v_cyls], ax
2:  xor ax, ax
    mov es, ax
    popa
    ret

disk_reset:
    push ax
    push dx
    xor ax, ax
    mov dl, [v_drive]
    int 0x13
    pop dx
    pop ax
    ret

# disk_read: eax = LBA, cx = setores, destino [rd_seg]:[rd_off]. CF = 1 se falhar
disk_read:
    pusha
    push es
    mov [rd_lba], eax
    mov [rd_cnt], cx
    cmp byte ptr [v_edd], 0
    je dr_chs
    mov byte ptr [dap], 0x10
    mov byte ptr [dap + 1], 0
    mov [dap + 2], cx
    mov ax, [rd_off]
    mov [dap + 4], ax
    mov ax, [rd_seg]
    mov [dap + 6], ax
    mov eax, [rd_lba]
    mov [dap + 8], eax
    mov dword ptr [dap + 12], 0
    mov byte ptr [rd_try], 3
dr_edd:
    mov dl, [v_drive]
    mov si, offset dap
    mov ah, 0x42
    int 0x13
    jnc dr_ok
    mov [v_err], ah
    call disk_reset
    dec byte ptr [rd_try]
    jnz dr_edd
    jmp dr_fail
dr_chs:
    cmp word ptr [rd_lba + 2], 0
    jne dr_fail
    cmp word ptr [v_spt], 0
    je dr_fail
    cmp word ptr [v_heads], 0
    je dr_fail
dr_chs_sec:
    cmp word ptr [rd_cnt], 0
    je dr_ok
    mov byte ptr [rd_try], 3
dr_chs_try:
    mov ax, [rd_lba]
    xor dx, dx
    div word ptr [v_spt]
    mov cl, dl
    inc cl
    xor dx, dx
    div word ptr [v_heads]
    cmp ax, 1024
    jae dr_fail
    mov dh, dl
    mov ch, al
    shl ah, 6
    or cl, ah
    mov dl, [v_drive]
    mov bx, [rd_off]
    mov ax, [rd_seg]
    mov es, ax
    mov ax, 0x0201
    int 0x13
    jnc dr_chs_ok
    mov [v_err], ah
    call disk_reset
    dec byte ptr [rd_try]
    jnz dr_chs_try
    jmp dr_fail
dr_chs_ok:
    inc dword ptr [rd_lba]
    add word ptr [rd_off], 512
    dec word ptr [rd_cnt]
    jmp dr_chs_sec
dr_ok:
    clc
    jmp dr_ret
dr_fail:
    stc
dr_ret:
    pop es
    popa
    ret

e820_collect:
    pusha
    mov word ptr [v_e820n], 0
    mov dword ptr [v_ram_bytes], 0
    xor ebx, ebx
    mov di, E820_BUF
e820_next:
    mov dword ptr [di + 20], 1
    mov eax, 0xe820
    mov edx, 0x534d4150
    mov ecx, 24
    int 0x15
    jc e820_end
    cmp eax, 0x534d4150
    jne e820_end
    mov eax, [di + 8]
    or eax, [di + 12]
    jz 1f                               # ignora entradas de tamanho zero
    inc word ptr [v_e820n]
    add di, 24
1:  test ebx, ebx
    jz e820_end
    cmp word ptr [v_e820n], E820_MAX
    jb e820_next
e820_end:
    mov cx, [v_e820n]
    test cx, cx
    jz e820_old
    mov si, E820_BUF
    xor edx, edx                        # soma da RAM utilizavel
1:  cmp dword ptr [si + 16], 1
    jne 3f
    mov eax, [si + 8]
    cmp dword ptr [si + 12], 0
    je 2f
    mov eax, 0xffffffff
2:  add edx, eax
    jnc 3f
    mov edx, 0xffffffff
3:  add si, 24
    loop 1b
    mov [v_ram_bytes], edx
    popa
    ret
e820_old:
    mov ah, 0x88                        # BIOS antigo: KiB acima de 1 MiB
    int 0x15
    jc 1f
    movzx eax, ax
    add eax, 1024
    shl eax, 10
    mov [v_ram_bytes], eax
1:  popa
    ret

# e820_entry_ptr: cx = indice -> si = entrada
e820_entry_ptr:
    push ax
    push dx
    mov ax, cx
    mov dx, 24
    mul dx
    add ax, E820_BUF
    mov si, ax
    pop dx
    pop ax
    ret

# e820_clip: si = entrada -> eax = inicio, edx = fim (alinhados a 16 bytes,
# limitados a [1 MiB, 4 GiB)). CF = 1 se a entrada nao for testavel.
e820_clip:
    cmp dword ptr [si + 16], 1
    jne ec_skip
    cmp dword ptr [si + 4], 0
    jne ec_skip
    mov eax, [si]
    mov edx, [si + 8]
    cmp dword ptr [si + 12], 0
    je 1f
    mov edx, 0xffffffff
1:  add edx, eax
    jnc 2f
    mov edx, 0xffffffff
2:  cmp eax, 0x100000
    jae 3f
    mov eax, 0x100000
3:  add eax, 15
    jc ec_skip
    and eax, 0xfffffff0
    and edx, 0xfffffff0
    cmp eax, edx
    jae ec_skip
    clc
    ret
ec_skip:
    stc
    ret

# show_e820: lista o mapa de memoria
show_e820:
    pusha
    call cls
    call show_e820_head
    cmp word ptr [v_e820n], 0
    jne 1f
    mov si, offset s_noe820
    call puts
    jmp se_wait
1:  xor cx, cx
se_loop:
    cmp cx, [v_e820n]
    jae se_total
    cmp byte ptr [v_row], 23
    jb 2f
    push cx
    mov si, offset s_more
    call puts
    call wait_key
    call cls
    call show_e820_head
    pop cx
2:  call e820_entry_ptr
    mov eax, [si + 4]
    call print_hex32
    mov eax, [si]
    call print_hex32
    mov al, 0x20
    call putc
    call putc
    mov eax, [si + 12]
    call print_hex32
    mov eax, [si + 8]
    call print_hex32
    mov al, 0x20
    call putc
    call putc
    mov eax, [si + 16]
    mov di, offset s_t_unk
    cmp eax, 1
    jb 3f
    cmp eax, 5
    ja 3f
    dec ax
    shl ax, 1
    mov bx, ax
    mov di, [type_names + bx]
3:  push si
    mov si, di
    call puts
    pop si
    call nl
    inc cx
    jmp se_loop
se_total:
    call nl
    mov si, offset s_total
    call puts
    mov eax, [v_ram_bytes]
    shr eax, 20
    call print_dec
    mov si, offset s_mib
    call puts
    call nl
se_wait:
    call nl
    mov si, offset s_anykey
    call puts
    call wait_key
    popa
    ret

show_e820_head:
    mov al, [a_title]
    mov [v_attr], al
    mov si, offset s_e820_title
    call puts
    call nl
    call nl
    mov si, offset s_e820_cols
    call puts
    call nl
    mov al, [a_norm]
    mov [v_attr], al
    ret

# =========================================================================
#  Informacoes de hardware
# =========================================================================
cpuid_check:                            # CF = 1 se CPUID existe
    push eax
    push ecx
    pushfd
    pop eax
    mov ecx, eax
    xor eax, 0x200000
    push eax
    popfd
    pushfd
    pop eax
    push ecx
    popfd
    xor eax, ecx
    jz 1f
    pop ecx
    pop eax
    stc
    ret
1:  pop ecx
    pop eax
    clc
    ret

hwinfo:
    pusha
    call cls
    mov al, [a_title]
    mov [v_attr], al
    mov si, offset s_hw_title
    call puts
    call nl
    call nl
    mov al, [a_norm]
    mov [v_attr], al

    mov si, offset s_hw_drive
    call puts
    mov al, [v_drive]
    call print_hex8
    mov si, offset s_hw_fixed
    cmp byte ptr [v_drive], 0x80
    jae 1f
    mov si, offset s_hw_floppy
1:  call puts
    call nl

    mov si, offset s_hw_chs
    call puts
    movzx eax, word ptr [v_cyls]
    call print_dec
    mov al, '/'
    call putc
    movzx eax, word ptr [v_heads]
    call print_dec
    mov al, '/'
    call putc
    movzx eax, word ptr [v_spt]
    call print_dec
    cmp dword ptr [v_totsec], 0
    je 2f
    mov si, offset s_hw_size
    call puts
    mov eax, [v_totsec]
    shr eax, 11
    call print_dec
    mov si, offset s_mib
    call puts
2:  call nl

    mov si, offset s_hw_edd
    call puts
    mov si, offset s_nao
    cmp byte ptr [v_edd], 0
    je 3f
    mov si, offset s_sim
3:  call puts
    mov si, offset s_hw_fixedn
    call puts
    movzx eax, byte ptr [0x475]
    call print_dec
    call nl

    mov si, offset s_hw_conv
    call puts
    int 0x12
    movzx eax, ax
    call print_dec
    mov si, offset s_kib
    call puts
    call nl

    mov si, offset s_hw_ram
    call puts
    mov eax, [v_ram_bytes]
    shr eax, 20
    call print_dec
    mov si, offset s_hw_ram2
    call puts
    movzx eax, word ptr [v_e820n]
    call print_dec
    call nl

    mov si, offset s_hw_cpu
    call puts
    call cpuid_check
    jc 4f
    mov si, offset s_hw_nocpuid
    call puts
    call nl
    jmp hw_video
4:  xor eax, eax
    cpuid
    mov [cpu_vendor], ebx
    mov [cpu_vendor + 4], edx
    mov [cpu_vendor + 8], ecx
    mov byte ptr [cpu_vendor + 12], 0
    mov [cpu_max], eax
    mov si, offset cpu_vendor
    call puts
    cmp dword ptr [cpu_max], 1
    jb 6f
    mov eax, 1
    cpuid
    mov ebx, eax
    mov ecx, ebx
    shr ecx, 8
    and ecx, 0x0f                       # familia
    mov edx, ebx
    shr edx, 4
    and edx, 0x0f                       # modelo
    cmp ecx, 6
    je 5f
    cmp ecx, 0x0f
    jne 51f
5:  mov eax, ebx
    shr eax, 12
    and eax, 0xf0
    add edx, eax
51: cmp ecx, 0x0f
    jne 52f
    mov eax, ebx
    shr eax, 20
    and eax, 0xff
    add ecx, eax
52: and ebx, 0x0f
    mov si, offset s_hw_fam
    call puts
    mov eax, ecx
    call print_dec
    mov si, offset s_hw_mod
    call puts
    mov eax, edx
    call print_dec
    mov si, offset s_hw_step
    call puts
    mov eax, ebx
    call print_dec
6:  call nl
    mov si, offset s_hw_lm
    call puts
    mov si, offset s_nao
    mov eax, 0x80000000
    cpuid
    cmp eax, 0x80000001
    jb 7f
    mov eax, 0x80000001
    cpuid
    bt edx, 29
    jnc 7f
    mov si, offset s_sim
7:  call puts
    call nl

hw_video:
    mov si, offset s_hw_vbe
    call puts
    mov dword ptr [DISK_BUF], 0x32454256        # "VBE2"
    mov ax, 0x4f00
    mov di, DISK_BUF
    int 0x10
    cmp ax, 0x004f
    jne 8f
    cmp dword ptr [DISK_BUF], 0x41534556        # "VESA"
    jne 8f
    mov al, [DISK_BUF + 5]
    add al, '0'
    call putc
    mov al, '.'
    call putc
    mov al, [DISK_BUF + 4]
    call print_hex8
    mov si, offset s_hw_vmem
    call puts
    movzx eax, word ptr [DISK_BUF + 18]
    shl eax, 6
    call print_dec
    mov si, offset s_kib
    call puts
    jmp 9f
8:  mov si, offset s_nao
    call puts
9:  call nl

    mov si, offset s_hw_date
    call puts
    push es
    mov ax, 0xf000
    mov es, ax
    mov bx, 0xfff5
    mov cx, 8
10: mov al, es:[bx]
    cmp al, 0x20
    jae 11f
    mov al, '?'
11: call putc
    inc bx
    loop 10b
    pop es
    call nl

    mov si, offset s_hw_com
    call puts
    mov ax, [0x400]
    call print_hex16
    mov si, offset s_hw_lpt
    call puts
    mov ax, [0x408]
    call print_hex16
    call nl

    mov si, offset s_hw_pci
    call puts
    mov ax, 0xb101
    xor edi, edi
    int 0x1a
    jc 12f
    cmp edx, 0x20494350                 # "PCI "
    jne 12f
    test ah, ah
    jnz 12f
    mov al, bh
    call print_hex8
    mov al, '.'
    call putc
    mov al, bl
    call print_hex8
    jmp 13f
12: mov si, offset s_nao
    call puts
13: call nl

    mov si, offset s_hw_a20
    call puts
    mov si, offset s_nao
    call a20_check
    jnc 14f
    mov si, offset s_sim
14: call puts
    call nl
    call nl
    mov si, offset s_anykey
    call puts
    call wait_key
    popa
    ret

# =========================================================================
#  Carregar o TexugOS
# =========================================================================
# do_boot: si = parametros (asciz), al = indice da entrada (0xFF = linha de
# comando). So retorna em caso de falha (CF = 1).
do_boot:
    pusha
    mov [bt_idx], al
    mov di, BOOTINFO
    mov dword ptr [di], 0x31534254      # "TBS1"
    mov byte ptr [di + 4], 0x10
    mov al, [v_drive]
    mov [di + 5], al
    mov al, [bt_idx]
    mov [di + 6], al
    mov byte ptr [di + 7], 0
    add di, 8
    mov cx, 119
    call copy_str

    call cls
    mov al, [a_title]
    mov [v_attr], al
    mov dh, 10
    mov dl, 10
    call gotoxy
    mov si, offset s_loading
    call puts
    mov al, [a_frame]
    mov [v_attr], al
    mov dh, 12
    mov dl, 10
    call gotoxy
    mov al, '['
    call putc
    mov dl, 59
    call gotoxy
    mov al, ']'
    call putc

    mov dword ptr [bt_lba], KLBA
    mov word ptr [bt_seg], KSEG
    mov byte ptr [bt_n], 0
bt_loop:
    mov word ptr [rd_off], 0
    mov ax, [bt_seg]
    mov [rd_seg], ax
    mov eax, [bt_lba]
    mov cx, 32
    call disk_read
    jc bt_fail
    add dword ptr [bt_lba], 32
    add word ptr [bt_seg], 0x0400
    movzx ax, byte ptr [bt_n]
    mov bx, ax
    shl ax, 1
    add ax, bx                          # 3 colunas por bloco
    add al, 11
    mov dl, al
    mov dh, 12
    call gotoxy
    mov al, [a_sel]
    mov [v_attr], al
    mov al, BLOCK
    mov cx, 3
    call putc_n
    inc byte ptr [bt_n]
    cmp byte ptr [bt_n], KSECTORS / 32
    jb bt_loop

    mov ax, 0x0003                      # texto limpo, cursor padrao
    int 0x10
    mov dl, [v_drive]
    .byte 0xea                          # jmp 1000:0000
    .word 0x0000, KSEG

bt_fail:
    call cls
    mov si, offset s_rderr
    call puts
    mov al, [v_err]
    call print_hex8
    call nl
    call nl
    mov si, offset s_anykey
    call puts
    call wait_key
    popa
    stc
    ret

# do_chain: dl = drive alvo. So retorna em caso de falha.
do_chain:
    pusha
    mov [ch_drv], dl
    call cls
    cmp dl, [v_drive]
    jne 1f
    mov si, offset s_ch_same
    jmp ch_msg
1:  mov si, offset s_ch_read
    call puts
    mov al, dl
    call print_hex8
    call nl
    mov byte ptr [rd_try], 3
2:  xor ax, ax
    mov es, ax
    mov dl, [ch_drv]
    xor dh, dh
    mov cx, 0x0001
    mov bx, 0x7c00
    mov ax, 0x0201
    int 0x13
    jnc 3f
    xor ax, ax
    mov dl, [ch_drv]
    int 0x13
    dec byte ptr [rd_try]
    jnz 2b
    mov si, offset s_ch_fail
    jmp ch_msg
3:  cmp word ptr [0x7dfe], 0xaa55
    je 4f
    mov si, offset s_ch_sig
ch_msg:
    call puts
    call nl
    call nl
    mov si, offset s_anykey
    call puts
    call wait_key
    popa
    stc
    ret
4:  mov ax, 0x0003
    int 0x10
    mov dl, [ch_drv]
    cli
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7c00
    sti
    .byte 0xea                          # jmp 0000:7C00
    .word 0x7c00, 0x0000

# =========================================================================
#  Reiniciar e desligar
# =========================================================================
do_reboot:
    cli
    call kbc_wait
    mov al, 0xfe                        # pulso de reset do controlador
    out 0x64, al
    mov cx, 0xffff
1:  loop 1b
    .byte 0xea                          # jmp FFFF:0000 (vetor de reset)
    .word 0x0000, 0xffff

do_poweroff:
    pusha
    mov ax, 0x5301                      # APM: conecta
    xor bx, bx
    int 0x15
    jc 1f
    mov ax, 0x530e                      # APM 1.2
    xor bx, bx
    mov cx, 0x0102
    int 0x15
    mov ax, 0x5307                      # estado: desligado
    mov bx, 1
    mov cx, 3
    int 0x15
1:  mov dx, 0x604                       # QEMU (ACPI PM)
    mov ax, 0x2000
    out dx, ax
    mov dx, 0xb004                      # QEMU antigo / Bochs
    out dx, ax
    mov dx, 0x4004                      # VirtualBox
    mov ax, 0x3400
    out dx, ax
    call cls
    mov si, offset s_nooff
    call puts
    call nl
    call nl
    mov si, offset s_anykey
    call puts
    call wait_key
    popa
    ret

# =========================================================================
#  Teste de memoria (destrutivo, acima de 1 MiB, via modo "unreal")
# =========================================================================
unreal_enter:
    push eax
    push bx
    cli
    lgdt [gdt_unreal_desc]
    mov eax, cr0
    or al, 1
    mov cr0, eax
    jmp 1f
1:  mov bx, 0x08
    mov es, bx
    mov fs, bx
    and al, 0xfe
    mov cr0, eax
    jmp 2f
2:  xor bx, bx
    mov es, bx                          # base 0, limite de 4 GiB permanece
    mov fs, bx
    sti
    pop bx
    pop eax
    ret

memtest:
    pusha
    call cls
    mov al, [a_title]
    mov [v_attr], al
    mov si, offset s_mt_title
    call puts
    call nl
    call nl
    mov al, [a_norm]
    mov [v_attr], al
    mov si, offset s_mt_warn
    call puts
    cmp word ptr [v_e820n], 0
    jne 1f
    mov si, offset s_noe820
    jmp mt_msg
1:  call a20_check
    jc 2f
    mov si, offset s_mt_a20
    jmp mt_msg
2:  call unreal_enter
    # total a testar
    mov dword ptr [mt_all], 0
    xor cx, cx
3:  cmp cx, [v_e820n]
    jae 5f
    call e820_entry_ptr
    call e820_clip
    jc 4f
    sub edx, eax
    add [mt_all], edx
4:  inc cx
    jmp 3b
5:  cmp dword ptr [mt_all], 0
    jne 6f
    mov si, offset s_mt_none
    jmp mt_msg
6:  mov dword ptr [mt_tested], 0
    mov dword ptr [mt_err], 0
    mov word ptr [mt_i], 0
mt_range:
    mov cx, [mt_i]
    cmp cx, [v_e820n]
    jae mt_finish
    call e820_entry_ptr
    call e820_clip
    jc mt_next_range
    mov [mt_cur], eax
    mov [mt_end], edx
mt_block:
    call unreal_enter
    mov eax, [mt_cur]
    mov ebx, [mt_end]
    sub ebx, eax
    cmp ebx, 0x100000
    jbe 7f
    mov ebx, 0x100000
7:  call test_block
    add [mt_cur], ebx
    add [mt_tested], ebx
    call mt_progress
    mov ah, 1
    int 0x16
    jz 8f
    xor ah, ah
    int 0x16
    cmp al, 0x1b
    je mt_abort
8:  mov eax, [mt_cur]
    cmp eax, [mt_end]
    jb mt_block
mt_next_range:
    inc word ptr [mt_i]
    jmp mt_range
mt_abort:
    mov dh, 20
    mov dl, 2
    call gotoxy
    mov si, offset s_mt_abort
    jmp mt_msg2
mt_finish:
    mov dh, 20
    mov dl, 2
    call gotoxy
    mov si, offset s_mt_done
    cmp dword ptr [mt_err], 0
    je mt_msg2
    mov si, offset s_mt_bad
    jmp mt_msg2
mt_msg:
    call puts
    call nl
mt_wait:
    call nl
    mov si, offset s_anykey
    call puts
    call wait_key
    popa
    ret
mt_msg2:
    call puts
    mov dh, 22
    mov dl, 2
    call gotoxy
    mov si, offset s_anykey
    call puts
    call wait_key
    popa
    ret

# test_block: eax = inicio, ebx = tamanho (multiplo de 16)
test_block:
    pushad
    mov [tb_start], eax
    mov [tb_len], ebx
    mov byte ptr [tb_pat], 0
tb_pat_loop:
    movzx si, byte ptr [tb_pat]
    shl si, 2
    mov ebx, [si + pat_tab]
    mov eax, ebx
    mov edi, [tb_start]
    mov ecx, [tb_len]
    shr ecx, 2
    cld
    rep stos dword ptr es:[edi], eax
    mov edi, [tb_start]
    mov ecx, [tb_len]
    shr ecx, 2
tb_verify:
    test ecx, ecx
    jz tb_pat_done
    mov eax, ebx
    repe scas eax, dword ptr es:[edi]
    je tb_pat_done
    mov edx, es:[edi - 4]
    mov eax, edi
    sub eax, 4
    push ecx
    push ebx
    call report_error
    pop ebx
    pop ecx
    jmp tb_verify
tb_pat_done:
    inc byte ptr [tb_pat]
    cmp byte ptr [tb_pat], 4
    jb tb_pat_loop
    mov edi, [tb_start]                 # padrao "endereco = conteudo"
    mov ecx, [tb_len]
    shr ecx, 2
1:  mov es:[edi], edi
    add edi, 4
    dec ecx
    jnz 1b
    mov edi, [tb_start]
    mov ecx, [tb_len]
    shr ecx, 2
2:  cmp es:[edi], edi
    je 3f
    mov edx, es:[edi]
    mov ebx, edi
    mov eax, edi
    push ecx
    push edi
    call report_error
    pop edi
    pop ecx
3:  add edi, 4
    dec ecx
    jnz 2b
    popad
    ret

# report_error: eax = endereco, ebx = esperado, edx = lido
report_error:
    pushad
    inc dword ptr [mt_err]
    cmp dword ptr [mt_err], 8
    ja 1f
    mov [re_a], eax
    mov [re_e], ebx
    mov [re_f], edx
    mov dh, 11
    add dh, byte ptr [mt_err]
    mov dl, 2
    call gotoxy
    mov byte ptr [v_attr], 0x4f
    mov si, offset s_mt_err
    call puts
    mov eax, [re_a]
    call print_hex32
    mov si, offset s_mt_exp
    call puts
    mov eax, [re_e]
    call print_hex32
    mov si, offset s_mt_got
    call puts
    mov eax, [re_f]
    call print_hex32
    mov al, [a_norm]
    mov [v_attr], al
1:  popad
    ret

mt_progress:
    pusha
    mov al, [a_norm]
    mov [v_attr], al
    mov dh, 6
    mov dl, 2
    call gotoxy
    mov si, offset s_mt_tested
    call puts
    mov eax, [mt_tested]
    shr eax, 20
    call print_dec
    mov si, offset s_mt_of
    call puts
    mov eax, [mt_all]
    shr eax, 20
    call print_dec
    mov si, offset s_mib
    call puts
    mov eax, [mt_tested]
    shr eax, 12
    mov ebx, 100
    mul ebx
    mov ecx, [mt_all]
    shr ecx, 12
    jnz 1f
    inc ecx
1:  div ecx
    cmp eax, 100
    jbe 2f
    mov eax, 100
2:  mov [mt_pct], al
    mov dl, 55
    mov dh, 6
    call gotoxy
    movzx eax, byte ptr [mt_pct]
    call print_dec
    mov al, '%'
    call putc
    mov dl, 70
    call pad_to
    mov dh, 8
    mov dl, 2
    call gotoxy
    mov al, [a_frame]
    mov [v_attr], al
    movzx cx, byte ptr [mt_pct]
    shr cx, 1
    mov al, BLOCK
    call putc_n
    mov al, [a_dim]
    mov [v_attr], al
    movzx cx, byte ptr [mt_pct]
    shr cx, 1
    neg cx
    add cx, 50
    mov al, 0xb0
    call putc_n
    popa
    ret

# =========================================================================
#  Dados
# =========================================================================
.macro ENTRY label, action, arg, params
    .word \label
    .byte \action, \arg
    .word \params
    .word 0
.endm

.macro PARAMPAD name
    .fill 120 - (. - \name), 1, 0
.endm

entries:
    ENTRY e_l0, ACT_BOOT,    0, p_0
    ENTRY e_l1, ACT_BOOT,    0, p_1
    ENTRY e_l2, ACT_BOOT,    0, p_2
    ENTRY e_l3, ACT_CHAIN,   0, 0
    ENTRY e_l4, ACT_MEMTEST, 0, 0
    ENTRY e_l5, ACT_HWINFO,  0, 0
    ENTRY e_l6, ACT_CLI,     0, 0
    ENTRY e_l7, ACT_REBOOT,  0, 0
    ENTRY e_l8, ACT_OFF,     0, 0

e_l0: .asciz "TexugOS"
e_l1: .asciz "TexugOS - modo seguro"
e_l2: .asciz "TexugOS - verbose (diagnóstico)"
e_l3: .asciz "Chainload: outro disco (BIOS)"
e_l4: .asciz "Teste de memória"
e_l5: .asciz "Hardware e dispositivos"
e_l6: .asciz "Linha de comando"
e_l7: .asciz "Reiniciar"
e_l8: .asciz "Desligar"

# Parametros editaveis (120 bytes cada: 119 caracteres + NUL)
p_0: .asciz "quiet"
    PARAMPAD p_0
p_1: .asciz "safe nonet"
    PARAMPAD p_1
p_2: .asciz "verbose debug"
    PARAMPAD p_2

# Temas: normal, selecao, moldura, titulo, apagado
themes:
    .byte 0x17, 0x70, 0x1f, 0x1e, 0x13      # azul (classico)
    .byte 0x02, 0x20, 0x0a, 0x0e, 0x08      # verde sobre preto
    .byte 0x06, 0x60, 0x0e, 0x0f, 0x08      # ambar
    .byte 0x70, 0x1f, 0x78, 0x74, 0x78      # claro

s_title:    .asciz "TBS - TexugOS Boot System 2.0"
s_params:   .asciz "Parâmetros: "
s_help1:    .asciz "\030/\031 selecionar    Enter iniciar    1-9 escolher    Home/End"
s_help2:    .asciz "e editar parâmetros    c linha de comando    t tema"
s_st1:      .asciz "Drive de boot: "
s_st2:      .asciz "    RAM: "
s_st3:      .asciz " MiB    EDD: "
s_sim:      .asciz "sim"
s_nao:      .asciz "nao"
s_cd1:      .asciz "Iniciando a entrada selecionada em "
s_cd2:      .asciz " s... (qualquer tecla cancela)"
s_edit1:    .asciz "Editando os parâmetros de: "
s_edit2:    .asciz "Enter = aceitar    Esc = cancelar    Ctrl+U = limpar"
s_edit3:    .asciz "Os parametros vao para o kernel no bloco de boot em 0x5800."
s_cli1:     .asciz "TBS - linha de comando. 'help' lista os comandos; 'exit' volta ao menu."
s_prompt:   .asciz "tbs> "
s_unknown:  .asciz "Comando desconhecido: "
s_theme:    .asciz "uso: theme 0-3\n"
s_usage_dump: .asciz "uso: dump LBA (hexadecimal)\n"
s_rderr:    .asciz "Falha ao ler o disco, erro BIOS 0x"
s_loading:  .asciz "Carregando o TexugOS..."
s_ch_same:  .asciz "Chainload: o drive alvo é o próprio drive de boot."
s_ch_read:  .asciz "Chainload: lendo o setor 0 do drive 0x"
s_ch_fail:  .asciz "Falha ao ler o drive alvo."
s_ch_sig:   .asciz "O setor 0 do drive alvo nao tem a assinatura 55AA."
s_nooff:    .asciz "Nao foi possível desligar (APM/ACPI indisponível)."
s_anykey:   .asciz "Pressione uma tecla para continuar..."
s_more:     .asciz "-- mais -- pressione uma tecla"
s_total:    .asciz "Total utilizável: "
s_mib:      .asciz " MiB"
s_kib:      .asciz " KiB"
s_noe820:   .asciz "Mapa E820 indisponível neste BIOS."
s_e820_title: .asciz "Mapa de memória (BIOS E820)"
s_e820_cols:  .asciz "Base              Tamanho           Tipo"
s_t_unk:    .asciz "Desconhecido"
s_t1:       .asciz "Utilizável"
s_t2:       .asciz "Reservado"
s_t3:       .asciz "ACPI reclamável"
s_t4:       .asciz "ACPI NVS"
s_t5:       .asciz "Defeituoso"

s_hw_title: .asciz "Hardware e dispositivos"
s_hw_drive: .asciz "Drive de boot:       0x"
s_hw_fixed: .asciz "  (disco)"
s_hw_floppy: .asciz "  (disquete)"
s_hw_chs:   .asciz "Geometria C/H/S:     "
s_hw_size:  .asciz "   tamanho (EDD): "
s_hw_edd:   .asciz "BIOS EDD (INT 13h):  "
s_hw_fixedn: .asciz "   discos fixos (BDA): "
s_hw_conv:  .asciz "Memória convencional: "
s_hw_ram:   .asciz "RAM utilizável:      "
s_hw_ram2:  .asciz " MiB   entradas E820: "
s_hw_cpu:   .asciz "CPU:                 "
s_hw_nocpuid: .asciz "sem CPUID (386/486 antigo)"
s_hw_fam:   .asciz "   família "
s_hw_mod:   .asciz "  modelo "
s_hw_step:  .asciz "  passo "
s_hw_lm:    .asciz "CPU 64 bits (LM):    "
s_hw_vbe:   .asciz "VBE:                 "
s_hw_vmem:  .asciz "   memória de vídeo: "
s_hw_date:  .asciz "Data do BIOS:        "
s_hw_com:   .asciz "COM1 / LPT1:         0x"
s_hw_lpt:   .asciz " / 0x"
s_hw_pci:   .asciz "BIOS PCI:            "
s_hw_a20:   .asciz "Linha A20 ativa:     "

s_mt_title: .asciz "Teste de memória"
s_mt_warn:  .asciz "Teste destrutivo da RAM acima de 1 MiB (o 1 MiB inferior nao e tocado).\nEsc interrompe.\n"
s_mt_a20:   .asciz "A20 desabilitada: teste impossível."
s_mt_none:  .asciz "Nenhuma faixa de RAM acima de 1 MiB para testar."
s_mt_tested: .asciz "Testado: "
s_mt_of:    .asciz " MiB de "
s_mt_abort: .asciz "Teste interrompido."
s_mt_done:  .asciz "Teste concluído: nenhum erro encontrado."
s_mt_bad:   .asciz "Teste concluído: ERROS de memória encontrados."
s_mt_err:   .asciz "ERRO em 0x"
s_mt_exp:   .asciz "  esperado 0x"
s_mt_got:   .asciz "  lido 0x"

s_clihelp:
    .ascii "  help          esta ajuda\n"
    .ascii "  ls            lista as entradas do menu\n"
    .ascii "  boot [args]   carrega o TexugOS com os parametros dados\n"
    .ascii "  chain [drv]   chainload de outro disco (drive em hex)\n"
    .ascii "  mem           mapa de memoria (E820)\n"
    .ascii "  memtest       teste de memoria\n"
    .ascii "  hw            informacoes de hardware\n"
    .ascii "  dump LBA      mostra 128 bytes de um setor (hex)\n"
    .ascii "  theme N       tema de cores 0-3\n"
    .ascii "  echo, clear, version\n"
    .ascii "  reboot, off   reiniciar / desligar\n"
    .asciz "  exit          volta ao menu\n"

type_names: .word s_t1, s_t2, s_t3, s_t4, s_t5

s_c_help:    .asciz "help"
s_c_q:       .asciz "?"
s_c_ls:      .asciz "ls"
s_c_list:    .asciz "list"
s_c_boot:    .asciz "boot"
s_c_chain:   .asciz "chain"
s_c_mem:     .asciz "mem"
s_c_hw:      .asciz "hw"
s_c_memtest: .asciz "memtest"
s_c_dump:    .asciz "dump"
s_c_reboot:  .asciz "reboot"
s_c_off:     .asciz "off"
s_c_poweroff: .asciz "poweroff"
s_c_theme:   .asciz "theme"
s_c_clear:   .asciz "clear"
s_c_cls:     .asciz "cls"
s_c_echo:    .asciz "echo"
s_c_exit:    .asciz "exit"
s_c_menu:    .asciz "menu"
s_c_version: .asciz "version"
s_c_ver:     .asciz "ver"

cmd_table:
    .word s_c_help, cmd_help
    .word s_c_q, cmd_help
    .word s_c_ls, cmd_ls
    .word s_c_list, cmd_ls
    .word s_c_boot, cmd_boot
    .word s_c_chain, cmd_chain
    .word s_c_mem, cmd_mem
    .word s_c_hw, cmd_hw
    .word s_c_memtest, cmd_memtest
    .word s_c_dump, cmd_dump
    .word s_c_reboot, cmd_reboot
    .word s_c_off, cmd_off
    .word s_c_poweroff, cmd_off
    .word s_c_theme, cmd_theme
    .word s_c_clear, cmd_clear
    .word s_c_cls, cmd_clear
    .word s_c_echo, cmd_echo
    .word s_c_exit, cmd_exit
    .word s_c_menu, cmd_exit
    .word s_c_version, cmd_version
    .word s_c_ver, cmd_version
    .word 0, 0

pat_tab:
    .long 0xaaaaaaaa, 0x55555555, 0x00000000, 0xffffffff

.balign 8
gdt_unreal:
    .quad 0x0000000000000000
    .quad 0x00cf92000000ffff
gdt_unreal_desc:
    .word 15
    .long gdt_unreal

# ---- variaveis ---------------------------------------------------------------
v_drive:    .byte 0
v_sel:      .byte 0
v_theme:    .byte 0
v_attr:     .byte 0x07
v_row:      .byte 0                     # v_row e v_col devem ser adjacentes
v_col:      .byte 0
a_norm:     .byte 0x07
a_sel:      .byte 0x70
a_frame:    .byte 0x07
a_title:    .byte 0x07
a_dim:      .byte 0x07
cd_active:  .byte 0
cd_left:    .byte 0
v_edd:      .byte 0
v_err:      .byte 0
dm_i:       .byte 0
box_r:      .byte 0
box_c:      .byte 0
box_h:      .byte 0
box_w:      .byte 0
box_n:      .byte 0
rd_try:     .byte 0
bt_idx:     .byte 0
bt_n:       .byte 0
ch_drv:     .byte 0
tb_pat:     .byte 0
mt_pct:     .byte 0
rl_row:     .byte 0
rl_col:     .byte 0
.balign 2
v_spt:      .word 0
v_heads:    .word 0
v_cyls:     .word 0
v_e820n:    .word 0
rl_buf:     .word 0
rl_max:     .word 0
rl_len:     .word 0
cmd_ptr:    .word 0
cmd_args:   .word 0
rd_off:     .word 0
rd_seg:     .word 0
rd_cnt:     .word 0
bt_seg:     .word 0
mt_i:       .word 0
.balign 4
v_tick:     .long 0
v_totsec:   .long 0
v_ram_bytes: .long 0
rd_lba:     .long 0
bt_lba:     .long 0
mt_all:     .long 0
mt_tested:  .long 0
mt_err:     .long 0
mt_cur:     .long 0
mt_end:     .long 0
tb_start:   .long 0
tb_len:     .long 0
re_a:       .long 0
re_e:       .long 0
re_f:       .long 0
cpu_max:    .long 0
dap:        .fill 16, 1, 0
cpu_vendor: .fill 16, 1, 0
tbs_end: