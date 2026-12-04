start:
    push class_info
    call [IAT_RegisterClassA]
    test eax, eax
    jz .class_failed

    push dword 0
    push dword 0
    push dword 0
    push dword 0
    push dword 32
    push dword 48
    push dword 0
    push dword 0
    push dword 0
    push title
    push class_name
    call [IAT_CreateWindowA]
    test eax, eax
    jz .window_failed

    mov ecx, 1000
.render:
    dec ecx
    jnz .render

    push dword 42
    call [IAT_ExitProcess]
.window_failed:
    push dword 41
    call [IAT_ExitProcess]
.class_failed:
    push dword 40
    call [IAT_ExitProcess]

class_info:
    dd 0
    dd 0
    times 7 dd 0
    dd class_name

class_name:
    db "WinVMTest", 0
title:
    db "GUI instruction limit", 0
