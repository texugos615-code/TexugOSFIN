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
#define TEF_SYSCALL_FILE_LIST 17u
#define TEF_SYSCALL_FILE_READ 18u

#define TEF_HTTP_URL_MAX 160u
#define TEF_HTTP_RESPONSE_MAX 1024u

/* File access (read-only, root directory of the FAT32 volume, *.PNG only).
 * Names are 8.3 or long names of at most TEF_FILE_NAME_MAX characters. */
#define TEF_FILE_NAME_MAX 31u
#define TEF_FILE_LIST_MAX 64u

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

/* One entry returned by TEF_SYSCALL_FILE_LIST. */
struct tef_file_entry {
    char name[TEF_FILE_NAME_MAX + 1u];
    uint32_t size;
};

/* Lists up to max_entries (<= TEF_FILE_LIST_MAX) PNG files of the root
 * directory into entries[] and returns how many were stored (0 = none or
 * error). entries must lie inside the app's code/data/BSS. */
static inline uint32_t tef_file_list(struct tef_file_entry *entries,
                                     uint32_t max_entries)
{
    return tef_syscall6(TEF_SYSCALL_FILE_LIST,
                        (uint32_t)(uintptr_t)entries, max_entries,
                        0u, 0u, 0u);
}

/* Reads the whole file `name` into buffer[0..capacity). Returns 1 on
 * success. *size always receives the file size when the file exists, so a
 * return of 0 with *size > capacity means "file too large". */
static inline uint32_t tef_file_read(const char *name, void *buffer,
                                     uint32_t capacity, uint32_t *size)
{
    return tef_syscall6(TEF_SYSCALL_FILE_READ,
                        (uint32_t)(uintptr_t)name,
                        (uint32_t)(uintptr_t)buffer, capacity,
                        (uint32_t)(uintptr_t)size, 0u);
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