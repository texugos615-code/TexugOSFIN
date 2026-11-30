#ifndef TEXUGOS_TEF_SYSCALLS_H
#define TEXUGOS_TEF_SYSCALLS_H

#include <stdint.h>

#define TEF_SYSCALL_EXIT 2u
#define TEF_SYSCALL_WRITE_CHAR 3u
#define TEF_SYSCALL_GUI_READ_KEY 4u
#define TEF_SYSCALL_GUI_FILL_RECT 5u
#define TEF_SYSCALL_GUI_DRAW_TEXT 6u
#define TEF_SYSCALL_GUI_PRESENT 7u
#define TEF_SYSCALL_TICKS 8u
#define TEF_SYSCALL_GUI_BEGIN_FRAME 9u
#define TEF_SYSCALL_READ_CHAR 10u
#define TEF_SYSCALL_WRITE_STRING 11u
#define TEF_SYSCALL_CLEAR_TERMINAL 12u
#define TEF_SYSCALL_MOUSE_STATE 13u
#define TEF_SYSCALL_HTTP_GET 14u
#define TEF_SYSCALL_YIELD 15u
#define TEF_SYSCALL_GUI_MOUSE_LOCAL 16u

#define TEF_HTTP_URL_MAX 160u
#define TEF_HTTP_RESPONSE_MAX 1024u

struct tef_mouse_state {
    uint32_t packets;
    uint32_t x;
    uint32_t y;
    uint32_t buttons;
};

static inline uint32_t tef_syscall6(uint32_t number, uint32_t argument1,
                                    uint32_t argument2, uint32_t argument3,
                                    uint32_t argument4, uint32_t argument5)
{
    register uint32_t eax __asm__("eax") = number;
    register uint32_t ebx __asm__("ebx") = argument1;
    register uint32_t ecx __asm__("ecx") = argument2;
    register uint32_t edx __asm__("edx") = argument3;
    register uint32_t esi __asm__("esi") = argument4;
    register uint32_t edi __asm__("edi") = argument5;
    __asm__ volatile ("int $0x80"
                      : "+a"(eax)
                      : "b"(ebx), "c"(ecx), "d"(edx), "S"(esi), "D"(edi)
                      : "memory", "cc");
    return eax;
}

static inline uint32_t tef_write_char(char character)
{
    return tef_syscall6(TEF_SYSCALL_WRITE_CHAR, (uint8_t)character,
                        0u, 0u, 0u, 0u);
}

static inline uint32_t tef_read_char(void)
{
    return tef_syscall6(TEF_SYSCALL_READ_CHAR, 0u, 0u, 0u, 0u, 0u);
}

static inline uint32_t tef_write_string(const char *text)
{
    return tef_syscall6(TEF_SYSCALL_WRITE_STRING,
                        (uint32_t)(uintptr_t)text, 0u, 0u, 0u, 0u);
}

static inline uint32_t tef_clear_terminal(void)
{
    return tef_syscall6(TEF_SYSCALL_CLEAR_TERMINAL, 0u, 0u, 0u, 0u, 0u);
}

static inline uint32_t tef_get_mouse_state(struct tef_mouse_state *state)
{
    return tef_syscall6(TEF_SYSCALL_MOUSE_STATE,
                        (uint32_t)(uintptr_t)state, 0u, 0u, 0u, 0u);
}

/* Graphical TEFs only: mouse relative to the app content area. x/y are
 * signed (negative or beyond the window = outside it). A left click is
 * latched by the driver until read: clicked != 0 means a press happened since
 * the last call, at click_x/click_y (same relative coordinates). */
struct tef_mouse_local {
    int32_t x;
    int32_t y;
    uint32_t buttons;
    int32_t click_x;
    int32_t click_y;
    uint32_t clicked;
};

static inline uint32_t tef_gui_mouse_local(struct tef_mouse_local *state)
{
    return tef_syscall6(TEF_SYSCALL_GUI_MOUSE_LOCAL,
                        (uint32_t)(uintptr_t)state, 0u, 0u, 0u, 0u);
}

static inline uint32_t tef_http_get(const char *url, char *response,
                                    uint32_t capacity,
                                    uint32_t *response_length)
{
    return tef_syscall6(TEF_SYSCALL_HTTP_GET,
                        (uint32_t)(uintptr_t)url,
                        (uint32_t)(uintptr_t)response, capacity,
                        (uint32_t)(uintptr_t)response_length, 0u);
}

static inline uint32_t tef_ticks(void)
{
    return tef_syscall6(TEF_SYSCALL_TICKS, 0u, 0u, 0u, 0u, 0u);
}

static inline void tef_yield(void)
{
    (void)tef_syscall6(TEF_SYSCALL_YIELD, 0u, 0u, 0u, 0u, 0u);
}

static inline void tef_exit(uint32_t status)
{
    (void)tef_syscall6(TEF_SYSCALL_EXIT, status, 0u, 0u, 0u, 0u);
}

#endif