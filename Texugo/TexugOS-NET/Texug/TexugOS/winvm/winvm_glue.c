/*
 * Cola entre o WinVM e o kernel do TexugOS: arquivo (FAT32), console,
 * teclado e relogio. Usa frames fisicos contiguos para acomodar a imagem,
 * o estado da VM e a memoria convidada sem depender do heap pequeno do kernel.
 *
 * Teclas: Esc ou Ctrl+C cancelam o programa. Enter NAO cancela (ao contrario
 * dos TEFs), pois programas de console precisam dele para ler linhas.
 */
#include <stdint.h>

#include "ata.h"
#include "console.h"
#include "desktop.h"
#include "fat32.h"
#include "frame_allocator.h"
#include "paging.h"
#include "winvm.h"
#include "winvm_glue.h"

#define WINVM_PAGE_SIZE 4096u
#define WINVM_ARENA_MAX (20u * 1024u * 1024u)
#define WINVM_ARENA_MIN (8u * 1024u * 1024u)
#define WINVM_ARENA_STEP (4u * 1024u * 1024u)
#define WINVM_MEMORY_RESERVE (64u * 1024u)
#ifndef WINVM_FILE_MAX
#define WINVM_FILE_MAX (2u * 1024u * 1024u)
#endif

int keyboard_read_character(char *out);
void keyboard_discard_pending_input(void);
void keyboard_clear_enter_pressed(void);
uint32_t pit_ticks_read(void);

static uint8_t *arena;
static uint32_t arena_size;
static uint32_t arena_used;
static int pending_key = -1;
static uint8_t gui_active;

struct winvm_file_context {
    uint32_t directory;
};

static void *arena_alloc(void *context, uint32_t size)
{
    uint32_t start = (arena_used + 15u) & ~15u;

    (void)context;
    if (arena == 0 || start > arena_size || size > arena_size - start) {
        return 0;
    }
    arena_used = start + size;
    return arena + start;
}

static void arena_release(void *context, void *pointer)
{
    (void)context;
    (void)pointer; /* tudo e devolvido de uma vez ao fim da execucao */
}

static int arena_allocate(void)
{
    for (uint32_t size = WINVM_ARENA_MAX; size >= WINVM_ARENA_MIN;
         size -= WINVM_ARENA_STEP) {
        uint32_t physical = frame_allocate_contiguous(
            size / WINVM_PAGE_SIZE, PAGING_IDENTITY_MAP_BYTES);
        if (physical != FRAME_INVALID) {
            arena = (uint8_t *)(uintptr_t)physical;
            arena_size = size;
            arena_used = 0u;
            return 1;
        }
    }
    return 0;
}

static void arena_free(void)
{
    if (arena == 0) {
        return;
    }
    uint32_t physical = (uint32_t)(uintptr_t)arena;
    for (uint32_t offset = 0u; offset < arena_size;
         offset += WINVM_PAGE_SIZE) {
        (void)frame_free(physical + offset);
    }
    arena = 0;
    arena_size = 0u;
    arena_used = 0u;
}

static void host_putc(void *context, char character)
{
    (void)context;
    console_write_character(character);
}

/* pega uma tecla do driver sem perde-la: should_cancel e getc a dividem */
static int fetch_key(void)
{
    char key;

    if (pending_key < 0 && keyboard_read_character(&key)) {
        pending_key = (unsigned char)key;
    }
    return pending_key;
}

static int host_getc(void *context)
{
    int key;

    (void)context;
    key = fetch_key();
    if (key < 0) {
#if defined(__i386__)
        __asm__ volatile("sti; hlt; cli" ::: "memory"); /* espera um tick */
#endif
        return -1;
    }
    pending_key = -1;
    return key;
}

static uint32_t host_milliseconds(void *context)
{
    (void)context;
    return pit_ticks_read() * 10u; /* PIT a 100 Hz */
}

static int host_should_cancel(void *context)
{
    int key;

    (void)context;
    if (gui_active != 0u) {
        char character;
        pending_key = -1;
        while (keyboard_read_character(&character)) {
            if ((uint8_t)character == 3u) {
                return 1;
            }
        }
        return 0;
    }
    key = fetch_key();
    if (key == 3 || (key == 27 && gui_active == 0u)) {
        pending_key = -1;
        return 1;
    }
    if (key == 27 && gui_active != 0u) {
        pending_key = -1;
    }
    return 0;
}

static int host_gui_open(void *context, const char *title, uint32_t width,
                         uint32_t height)
{
    (void)context;
    if (!desktop_winvm_open(title, width, height)) {
        return 0;
    }
    gui_active = 1u;
    return 1;
}

static void host_gui_close(void *context)
{
    (void)context;
    if (gui_active != 0u) {
        desktop_winvm_close();
        gui_active = 0u;
    }
}

static void host_gui_fill_rect(void *context, int32_t x, int32_t y,
                               uint32_t width, uint32_t height,
                               uint8_t color)
{
    (void)context;
    desktop_winvm_fill_rect(x, y, width, height, color);
}

static void host_gui_draw_text(void *context, int32_t x, int32_t y,
                               const char *text, uint8_t color)
{
    (void)context;
    desktop_winvm_draw_text(x, y, text, color);
}

static void host_gui_blit_rgb32(void *context, int32_t x, int32_t y,
                                uint32_t dest_width, uint32_t dest_height,
                                const uint8_t *pixels, uint32_t source_width,
                                uint32_t source_height, uint32_t stride,
                                int top_down)
{
    (void)context;
    desktop_winvm_blit_rgb32(x, y, dest_width, dest_height, pixels,
                             source_width, source_height, stride, top_down);
}

static void host_gui_set_title(void *context, const char *title)
{
    (void)context;
    desktop_winvm_set_title(title);
}

static void host_gui_present(void *context)
{
    (void)context;
    desktop_winvm_present();
}

static int host_gui_poll(void *context, struct winvm_gui_event *event)
{
    (void)context;
    return desktop_winvm_poll(&event->message, &event->wparam,
                              &event->x, &event->y);
}

static void host_gui_wait(void *context)
{
    (void)context;
#if defined(__i386__)
    __asm__ volatile ("sti\n\thlt\n\tcli" : : : "memory");
#endif
    desktop_refresh();
}

static const char *host_file_basename(const char *path, char name[256])
{
    uint32_t start = 0u;
    uint32_t length = 0u;

    while (path[length] != '\0') {
        if (path[length] == '/' || path[length] == '\\') {
            start = length + 1u;
        }
        ++length;
    }
    if (length - start >= 256u) {
        return 0;
    }
    for (uint32_t index = start; index <= length; ++index) {
        name[index - start] = path[index];
    }
    return name;
}

static int host_file_size(void *context, const char *path, uint32_t *size)
{
    struct winvm_file_context *file_context = context;
    struct fat32_entry entry;
    char name[256];
    const char *basename = host_file_basename(path, name);

    if (basename == 0 || size == 0 ||
        !fat32_find(file_context->directory, basename, &entry) ||
        (entry.attributes & FAT32_ATTRIBUTE_DIRECTORY) != 0u) {
        return 0;
    }
    *size = entry.size;
    return 1;
}

static int host_file_read(void *context, const char *path, void *buffer,
                          uint32_t capacity, uint32_t *size)
{
    struct winvm_file_context *file_context = context;
    char name[256];
    const char *basename = host_file_basename(path, name);

    return basename != 0 && size != 0 &&
           fat32_read_file(file_context->directory, basename, buffer,
                           capacity, size);
}

static int host_directory_create(void *context, const char *path)
{
    struct winvm_file_context *file_context = context;
    struct fat32_entry existing;
    char name[256];
    uint32_t length = 0u;
    uint32_t start = 0u;
    uint32_t end;

    while (path[length] != '\0') {
        if (length + 1u >= sizeof(name)) {
            return 36; /* ENAMETOOLONG */
        }
        ++length;
    }
    if (length == 0u) {
        return 2; /* ENOENT */
    }
    if (length >= 2u && path[0] == '.' &&
        (path[1] == '/' || path[1] == '\\')) {
        start = 2u;
    }
    end = length;
    if (end > start && (path[end - 1u] == '/' || path[end - 1u] == '\\')) {
        --end;
    }
    if (start == end || (end - start == 1u && path[start] == '.')) {
        return 17; /* EEXIST: the path names the current directory */
    }
    if ((end - start == 2u && path[start] == '.' &&
         path[start + 1u] == '.') ||
        (start == 0u && path[0] == '.') ||
        end - start >= sizeof(name)) {
        return 13; /* EACCES */
    }
    for (uint32_t index = start; index < end; ++index) {
        if (path[index] == '/' || path[index] == '\\' ||
            path[index] == ':') {
            return 13; /* EACCES: only current-directory paths are allowed */
        }
        name[index - start] = path[index];
    }
    name[end - start] = '\0';
    if (fat32_find(file_context->directory, name, &existing)) {
        return 17; /* EEXIST */
    }
    if (ata_storage_read_only()) {
        return 13; /* EACCES */
    }

    uint32_t cluster;
    return fat32_create_directory(file_context->directory, name, &cluster)
               ? 0
               : 5; /* EIO */
}

static int has_exe_extension(const char *name)
{
    uint32_t n = 0;

    while (name[n]) {
        n++;
    }
    if (n < 5 || name[n - 4] != '.') {
        return 0;
    }
    return (name[n - 3] | 0x20) == 'e' && (name[n - 2] | 0x20) == 'x' &&
           (name[n - 1] | 0x20) == 'e';
}

int winvm_run_file(uint32_t directory, const char *name, const char *cmdline)
{
    struct winvm_host host;
    struct winvm_result result;
    struct winvm_file_context file_context = {.directory = directory};
    uint32_t size = 0, i;
    uint8_t *file;

    if (!arena_allocate()) {
        console_write("Memoria fisica contigua insuficiente para WinVM.\n");
        return -1;
    }
    file = arena_alloc(0, WINVM_FILE_MAX);
    if (!file || !fat32_read_file(directory, name, file, WINVM_FILE_MAX, &size)) {
        console_write("Nao foi possivel ler o arquivo EXE (maximo ");
        console_write_u32(WINVM_FILE_MAX / 1024u);
        console_write(" KiB).\n");
        arena_free();
        return -1;
    }
    if (!winvm_is_pe32(file, size)) {
        console_write("Nao e um executavel Windows de 32 bits (PE32 x86).\n");
        arena_free();
        return -1;
    }

    for (i = 0; i < sizeof(host); i++) {
        ((uint8_t *)&host)[i] = 0;
    }
    host.context = &file_context;
    host.alloc = arena_alloc;
    host.release = arena_release;
    host.putc = host_putc;
    host.getc = host_getc;
    host.milliseconds = host_milliseconds;
    host.should_cancel = host_should_cancel;
    host.gui_open = host_gui_open;
    host.gui_close = host_gui_close;
    host.gui_fill_rect = host_gui_fill_rect;
    host.gui_draw_text = host_gui_draw_text;
    host.gui_blit_rgb32 = host_gui_blit_rgb32;
    host.gui_set_title = host_gui_set_title;
    host.file_size = host_file_size;
    host.file_read = host_file_read;
    host.directory_create = host_directory_create;
    host.gui_present = host_gui_present;
    host.gui_poll = host_gui_poll;
    host.gui_wait = host_gui_wait;
    host.memory_bytes = arena_size - WINVM_FILE_MAX - WINVM_MEMORY_RESERVE;

    pending_key = -1;
    gui_active = 0u;
    keyboard_discard_pending_input();
    winvm_run(file, size, cmdline ? cmdline : name, &host, &result);
    host_gui_close(0);
    arena_free();
    keyboard_clear_enter_pressed();
    keyboard_discard_pending_input();

    if (result.status == WINVM_EXITED) {
        console_write("\nPrograma EXE terminou com codigo ");
        console_write_u32(result.exit_code);
        console_write(".\n");
        return (int)result.exit_code;
    }
    console_write("\nWinVM: ");
    console_write(winvm_status_text(result.status));
    if (result.message[0]) {
        console_write(": ");
        console_write(result.message);
    }
    console_write("\n  EIP=");
    console_write_hex32(result.fault_eip);
    if (result.status == WINVM_ERR_MEMORY) {
        console_write(" endereco=");
        console_write_hex32(result.fault_address);
    }
    console_write(" opcode=");
    for (i = 0; i < 4; i++) {
        console_write_hex32(result.fault_opcode[i]);
        console_write(" ");
    }
    console_write("\n");
    return -1;
}

int winvm_shell_try_run(uint32_t directory, const char *name,
                        const char *cmdline)
{
    if (!name || !has_exe_extension(name)) {
        return 0;
    }
    winvm_run_file(directory, name, cmdline);
    return 1;
}