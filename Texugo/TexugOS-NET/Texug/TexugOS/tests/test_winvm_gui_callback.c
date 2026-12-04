#include <stdio.h>
#include <stdlib.h>

#include "../winvm/winvm_internal.h"

static uint8_t guest_memory[0x200000];

struct gui_state {
    uint32_t open_count;
    uint32_t fill_count;
    uint32_t text_count;
    uint32_t width;
    uint32_t height;
    uint32_t blit_count;
    uint32_t title_count;
    char title[32];
};

static void check(int condition, const char *description)
{
    if (!condition) {
        fprintf(stderr, "FAIL %s\n", description);
        exit(1);
    }
}

static uint32_t call_api(struct wvm *vm, const char *name,
                         const uint32_t *args, uint32_t arg_count)
{
    const struct wvm_api *api = wvm_api_find(name);
    uint32_t stack = 0x10000u;
    if (api == 0) {
        fprintf(stderr, "FAIL API %s is registered\n", name);
        exit(1);
    }
    vm->r[ESP] = stack;
    wvm_wr32(vm, stack, 0x1111u);
    for (uint32_t index = 0u; index < arg_count; ++index) {
        wvm_wr32(vm, stack + 4u + index * 4u, args[index]);
    }
    return api->function(vm);
}

static int gui_open(void *context, const char *title, uint32_t width,
                    uint32_t height)
{
    struct gui_state *state = context;
    uint32_t index = 0u;
    ++state->open_count;
    state->width = width;
    state->height = height;
    while (title[index] != '\0' && index + 1u < sizeof(state->title)) {
        state->title[index] = title[index];
        ++index;
    }
    state->title[index] = '\0';
    return 1;
}

static void gui_fill(void *context, int32_t x, int32_t y, uint32_t width,
                     uint32_t height, uint8_t color)
{
    struct gui_state *state = context;
    (void)x;
    (void)y;
    (void)color;
    check(width == 36u && height == 26u, "FillRect receives client dimensions");
    ++state->fill_count;
}

static void gui_text(void *context, int32_t x, int32_t y, const char *text,
                     uint8_t color)
{
    struct gui_state *state = context;
    (void)x;
    (void)y;
    (void)color;
    check(text[0] == 'O' && text[1] == 'K' && text[2] == '\0',
          "TextOutA forwards the supplied string");
    ++state->text_count;
}

static void gui_blit(void *context, int32_t x, int32_t y,
                     uint32_t dest_width, uint32_t dest_height,
                     const uint8_t *pixels, uint32_t source_width,
                     uint32_t source_height, uint32_t stride, int top_down)
{
    struct gui_state *state = context;
    if (source_width == 2u) {
        check(x == 0 && y == 0 && dest_width == 4u && dest_height == 2u &&
                  source_height == 1u && stride == 8u && top_down != 0 &&
                  pixels[0] == 3u && pixels[2] == 1u,
              "StretchDIBits forwards a top-down RGB32 bitmap");
    } else {
        check(x == 0 && y == 0 && dest_width == 640u &&
                  dest_height == 400u && source_width == 640u &&
                  source_height == 400u && stride == 2560u &&
                  top_down == 0 && pixels[0] == 9u && pixels[2] == 7u,
              "StretchDIBits forwards a 640x400 RGB32 framebuffer");
    }
    ++state->blit_count;
}

static void gui_set_title(void *context, const char *title)
{
    struct gui_state *state = context;
    uint32_t index = 0u;
    ++state->title_count;
    while (title[index] != '\0' && index + 1u < sizeof(state->title)) {
        state->title[index] = title[index];
        ++index;
    }
    state->title[index] = '\0';
}

static int file_size(void *context, const char *name, uint32_t *size)
{
    (void)context;
    if (name[0] != 'D' || name[1] != 'O' || name[2] != 'O' ||
        name[3] != 'M' || name[4] != '\0') {
        return 0;
    }
    *size = 6u;
    return 1;
}

static int file_read(void *context, const char *name, void *buffer,
                     uint32_t capacity, uint32_t *size)
{
    static const char data[] = "WAD123";
    (void)context;
    if (capacity < sizeof(data) - 1u || !file_size(context, name, size)) {
        return 0;
    }
    for (uint32_t index = 0u; index < sizeof(data) - 1u; ++index) {
        ((char *)buffer)[index] = data[index];
    }
    *size = sizeof(data) - 1u;
    return 1;
}

static int directory_create(void *context, const char *path)
{
    (void)context;
    if (path[0] == '.' && path[1] == '\0') {
        return 17;
    }
    if (path[0] == 's' && path[1] == 'a' && path[2] == 'v' &&
        path[3] == 'e' && path[4] == 'g' && path[5] == 'a' &&
        path[6] == 'm' && path[7] == 'e' && path[8] == '\0') {
        return 0;
    }
    return 13;
}

static int gui_poll(void *context, struct winvm_gui_event *event)
{
    (void)context;
    (void)event;
    return 0;
}

int main(void)
{
    struct wvm vm = {0};
    struct gui_state gui = {0};
    struct winvm_host host = {0};
    const uint32_t dispatch_stack = 0x10000u;
    const uint32_t message = 0x2000u;
    const uint32_t api_return = 0x1234u;
    const uint32_t callback_return = 0x5678u;

    host.context = &gui;
    host.gui_open = gui_open;
    host.gui_fill_rect = gui_fill;
    host.gui_draw_text = gui_text;
    host.gui_blit_rgb32 = gui_blit;
    host.gui_set_title = gui_set_title;
    host.gui_poll = gui_poll;
    host.file_size = file_size;
    host.file_read = file_read;
    host.directory_create = directory_create;
    vm.mem = guest_memory;
    vm.mem_size = sizeof(guest_memory);
    vm.host = &host;
    vm.pending_status = -1;
    vm.thunk_base = 0x30000u;
    vm.thunk_count = 3u;
    vm.thunks[1].api = wvm_api_find("GetVersion");
    vm.thunks[2].api = wvm_api_find("DispatchMessageA");
    check(vm.thunks[1].api != 0 && vm.thunks[2].api != 0,
          "test APIs are registered");

    guest_memory[0x2700u] = 'A';
    guest_memory[0x2701u] = 0xc3u;
    guest_memory[0x2702u] = 0xa9u;
    guest_memory[0x2703u] = '\0';
    uint32_t wide_query_args[] = {
        65001u, 0u, 0x2700u, 0xffffffffu, 0u, 0u,
    };
    uint32_t wide_output_args[] = {
        65001u, 0u, 0x2700u, 0xffffffffu, 0x2800u, 3u,
    };
    check(call_api(&vm, "MultiByteToWideChar", wide_query_args, 6u) == 3u &&
              call_api(&vm, "MultiByteToWideChar", wide_output_args, 6u) ==
                  3u &&
              wvm_rd16(&vm, 0x2800u) == 'A' &&
              wvm_rd16(&vm, 0x2802u) == 0x00e9u &&
              wvm_rd16(&vm, 0x2804u) == 0u,
          "MultiByteToWideChar queries and converts UTF-8 strings");
    guest_memory[0x2700u] = 0x80u;
    uint32_t acp_args[] = {0u, 0u, 0x2700u, 1u, 0x2810u, 1u};
    check(call_api(&vm, "MultiByteToWideChar", acp_args, 6u) == 1u &&
              wvm_rd16(&vm, 0x2810u) == 0x20acu,
          "MultiByteToWideChar converts Windows-1252 through the ACP");
    wvm_wr16(&vm, 0x2820u, 'D');
    wvm_wr16(&vm, 0x2822u, 'o');
    wvm_wr16(&vm, 0x2824u, 'o');
    wvm_wr16(&vm, 0x2826u, 'm');
    wvm_wr16(&vm, 0x2828u, 0u);
    wvm_wr16(&vm, 0x2830u, 'T');
    wvm_wr16(&vm, 0x2832u, 0u);
    struct winvm_host console_host = host;
    console_host.gui_open = 0;
    console_host.gui_poll = 0;
    vm.host = &console_host;
    uint32_t message_box_args[] = {0u, 0x2820u, 0x2830u, 0u};
    uint32_t message_box_result =
        call_api(&vm, "MessageBoxW", message_box_args, 4u);
    vm.host = &host;
    check(message_box_result == 1u,
          "MessageBoxW displays a UTF-16 message through the host");

    guest_memory[0x2840u] = 'D';
    guest_memory[0x2841u] = 'O';
    guest_memory[0x2842u] = 'O';
    guest_memory[0x2843u] = 'M';
    guest_memory[0x2850u] = 'd';
    guest_memory[0x2851u] = 'o';
    guest_memory[0x2852u] = 'o';
    guest_memory[0x2853u] = 'm';
    uint32_t strnicmp_args[] = {0x2840u, 0x2850u, 4u};
    check(call_api(&vm, "_strnicmp", strnicmp_args, 3u) == 0u,
          "CRT _strnicmp compares the requested prefix case-insensitively");
    uint32_t strnlen_args[] = {0x2840u, 8u};
    uint32_t strnlen_limited_args[] = {0x2840u, 3u};
    uint32_t strnlen_zero_args[] = {sizeof(guest_memory), 0u};
    check(call_api(&vm, "_strnlen", strnlen_args, 2u) == 4u &&
              call_api(&vm, "strnlen", strnlen_limited_args, 2u) == 3u &&
              call_api(&vm, "_strnlen", strnlen_zero_args, 2u) == 0u &&
              vm.pending_status < 0,
          "CRT _strnlen respects its bound and permits a zero-length query");
    uint32_t tolower_args[] = {'D'};
    uint32_t toupper_args[] = {'o'};
    check(call_api(&vm, "tolower", tolower_args, 1u) == 'd' &&
              call_api(&vm, "toupper", toupper_args, 1u) == 'O' &&
              call_api(&vm, "tolower", toupper_args, 1u) == 'o',
          "CRT case conversion changes ASCII letters and preserves others");

    wvm_wr32(&vm, 0x2400u, 48u);
    wvm_wr32(&vm, 0x2408u, 0x6000u);
    wvm_wr32(&vm, 0x2428u, 0x2500u);
    guest_memory[0x2500u] = 'T';
    guest_memory[0x2501u] = 'e';
    guest_memory[0x2502u] = 's';
    guest_memory[0x2503u] = 't';
    guest_memory[0x2504u] = '\0';
    guest_memory[0x2600u] = 'W';
    guest_memory[0x2601u] = 'i';
    guest_memory[0x2602u] = 'n';
    guest_memory[0x2603u] = 'V';
    guest_memory[0x2604u] = 'M';
    guest_memory[0x2605u] = ' ';
    guest_memory[0x2606u] = 'T';
    guest_memory[0x2607u] = 'e';
    guest_memory[0x2608u] = 's';
    guest_memory[0x2609u] = 't';
    guest_memory[0x260au] = '\0';
    uint32_t class_args[] = {0x2400u};
    check(call_api(&vm, "RegisterClassExA", class_args, 1u) == 1u,
          "RegisterClassExA registers a WndProc and class name");

    uint32_t create_args[] = {
        0u, 0x2500u, 0x2600u, 0x10000000u, 0u, 0u, 160u, 100u,
        0u, 0u, 0u, 0u,
    };
    check(call_api(&vm, "CreateWindowExA", create_args, 12u) == 0x10000u &&
              gui.open_count == 1u && gui.width == 160u &&
              gui.height == 100u && gui.title[0] == 'W',
          "CreateWindowExA opens a desktop window");
    uint32_t show_args[] = {0x10000u, 5u};
    uint32_t window_args[] = {0x10000u};
    (void)call_api(&vm, "ShowWindow", show_args, 2u);
    (void)call_api(&vm, "UpdateWindow", window_args, 1u);
    uint32_t rect_args[] = {0u, 0x2700u};
    check(call_api(&vm, "GetClientRect", rect_args, 2u) == 1u &&
              wvm_rd32(&vm, 0x2708u) == 160u &&
              wvm_rd32(&vm, 0x270cu) == 100u,
          "GetClientRect reports the requested client size");

    uint32_t brush_args[] = {0x000000ffu};
    uint32_t brush = call_api(&vm, "CreateSolidBrush", brush_args, 1u);
    wvm_wr32(&vm, 0x2800u, 4u);
    wvm_wr32(&vm, 0x2804u, 4u);
    wvm_wr32(&vm, 0x2808u, 40u);
    wvm_wr32(&vm, 0x280cu, 30u);
    uint32_t fill_args[] = {0x20000u, 0x2800u, brush};
    check(call_api(&vm, "FillRect", fill_args, 3u) == 1u &&
              gui.fill_count == 1u,
          "FillRect draws through the desktop host callback");
    guest_memory[0x2900u] = 'O';
    guest_memory[0x2901u] = 'K';
    guest_memory[0x2902u] = '\0';
    uint32_t text_args[] = {0x20000u, 2u, 3u, 0x2900u, 2u};
    check(call_api(&vm, "TextOutA", text_args, 5u) == 1u &&
              gui.text_count == 1u,
          "TextOutA draws through the desktop host callback");
    uint32_t dib_info = 0x2a00u;
    wvm_wr32(&vm, dib_info, 40u);
    wvm_wr32(&vm, dib_info + 4u, 2u);
    wvm_wr32(&vm, dib_info + 8u, 0xffffffffu);
    wvm_wr16(&vm, dib_info + 12u, 1u);
    wvm_wr16(&vm, dib_info + 14u, 32u);
    wvm_wr32(&vm, dib_info + 16u, 0u);
    guest_memory[0x2b00u] = 3u;
    guest_memory[0x2b01u] = 2u;
    guest_memory[0x2b02u] = 1u;
    guest_memory[0x2b04u] = 6u;
    guest_memory[0x2b06u] = 4u;
    uint32_t dib_args[] = {
        0x20000u, 0u, 0u, 4u, 2u, 0u, 0u, 2u, 1u,
        0x2b00u, dib_info, 0u, 0x00cc0020u,
    };
    check(call_api(&vm, "StretchDIBits", dib_args, 13u) == 2u &&
              gui.blit_count == 1u,
          "StretchDIBits routes RGB32 output to the host GUI");
    wvm_wr32(&vm, dib_info + 4u, 640u);
    wvm_wr32(&vm, dib_info + 8u, 400u);
    guest_memory[0x40000u] = 9u;
    guest_memory[0x40001u] = 8u;
    guest_memory[0x40002u] = 7u;
    uint32_t large_dib_args[] = {
        0x20000u, 0u, 0u, 640u, 400u, 0u, 0u, 640u, 400u,
        0x40000u, dib_info, 0u, 0x00cc0020u,
    };
    check(call_api(&vm, "StretchDIBits", large_dib_args, 13u) == 400u &&
              gui.blit_count == 2u,
          "StretchDIBits accepts Doom's 640x400 RGB32 framebuffer");
    guest_memory[0x2c00u] = 'D';
    guest_memory[0x2c01u] = 'O';
    guest_memory[0x2c02u] = 'O';
    guest_memory[0x2c03u] = 'M';
    guest_memory[0x2c04u] = '\0';
    guest_memory[0x2c10u] = 'r';
    guest_memory[0x2c11u] = 'b';
    guest_memory[0x2c12u] = '\0';
    wvm_heap_init(&vm, 0x30000u, sizeof(guest_memory));
    uint32_t fopen_args[] = {0x2c00u, 0x2c10u};
    uint32_t file_handle = call_api(&vm, "fopen", fopen_args, 2u);
    uint32_t fread_args[] = {0x2d00u, 1u, 6u, file_handle};
    check(file_handle != 0u && call_api(&vm, "fread", fread_args, 4u) == 6u &&
              guest_memory[0x2d00u] == 'W' &&
              guest_memory[0x2d05u] == '3',
          "CRT fopen/fread load a WAD-like file through the host");
    uint32_t fseek_args[] = {file_handle, 0u, 0u};
    uint32_t ftell_args[] = {file_handle};
    check(call_api(&vm, "fseek", fseek_args, 3u) == 0u &&
              call_api(&vm, "ftell", ftell_args, 1u) == 0u,
          "CRT fseek/ftell reposition the guest file");
    uint32_t fflush_args[] = {file_handle};
    uint32_t fflush_all_args[] = {0u};
    check(call_api(&vm, "fflush", fflush_args, 1u) == 0u &&
              call_api(&vm, "fflush", fflush_all_args, 1u) == 0u,
          "CRT fflush accepts read-only and all-stream flushes");
    uint32_t fclose_args[] = {file_handle};
    check(call_api(&vm, "fclose", fclose_args, 1u) == 0u,
          "CRT fclose releases the guest file buffer");
    const char duplicate_source[] = "Doom config";
    for (uint32_t index = 0u; index < sizeof(duplicate_source); ++index) {
        guest_memory[0x2e40u + index] = (uint8_t)duplicate_source[index];
    }
    uint32_t strdup_args[] = {0x2e40u};
    uint32_t duplicate = call_api(&vm, "_strdup", strdup_args, 1u);
    check(duplicate != 0u && duplicate != 0x2e40u &&
              wvm_rd8(&vm, duplicate) == 'D' &&
              wvm_rd8(&vm, duplicate + sizeof(duplicate_source) - 2u) == 'g' &&
              wvm_rd8(&vm, duplicate + sizeof(duplicate_source) - 1u) == '\0',
          "CRT _strdup allocates and copies a guest string");
    vm.crt_errno_addr = 0x2e20u;
    guest_memory[0x2e00u] = 's';
    guest_memory[0x2e01u] = 'a';
    guest_memory[0x2e02u] = 'v';
    guest_memory[0x2e03u] = 'e';
    guest_memory[0x2e04u] = 'g';
    guest_memory[0x2e05u] = 'a';
    guest_memory[0x2e06u] = 'm';
    guest_memory[0x2e07u] = 'e';
    guest_memory[0x2e08u] = '\0';
    uint32_t mkdir_args[] = {0x2e00u};
    check(call_api(&vm, "_mkdir", mkdir_args, 1u) == 0u,
          "CRT _mkdir forwards relative directory creation to the host");
    guest_memory[0x2e00u] = '.';
    guest_memory[0x2e01u] = '\0';
    check(call_api(&vm, "_mkdir", mkdir_args, 1u) == 0xFFFFFFFFu &&
              wvm_rd32(&vm, vm.crt_errno_addr) == 17u,
          "CRT _mkdir reports an existing directory through errno");
    const char format_text[] = "%s %d";
    const char format_value[] = "value";
    for (uint32_t index = 0u; index < sizeof(format_text); ++index) {
        guest_memory[0x2f00u + index] = (uint8_t)format_text[index];
    }
    for (uint32_t index = 0u; index < sizeof(format_value); ++index) {
        guest_memory[0x2f10u + index] = (uint8_t)format_value[index];
    }
    wvm_wr32(&vm, 0x2f20u, 0x2f10u);
    wvm_wr32(&vm, 0x2f24u, (uint32_t)-42);
    uint32_t vsnprintf_args[] = {0x2f40u, 32u, 0x2f00u, 0x2f20u};
    check(call_api(&vm, "_vsnprintf", vsnprintf_args, 4u) == 9u &&
              guest_memory[0x2f40u] == 'v' &&
              guest_memory[0x2f48u] == '2' &&
              guest_memory[0x2f49u] == '\0',
          "CRT _vsnprintf formats arguments from a guest va_list");
    vsnprintf_args[1] = 5u;
    check(call_api(&vm, "_vsnprintf", vsnprintf_args, 4u) == 0xffffffffu &&
              guest_memory[0x2f40u] == 'v' &&
              guest_memory[0x2f43u] == 'u' &&
              guest_memory[0x2f44u] == '\0',
          "CRT _vsnprintf bounds truncated output and returns -1");
    vsnprintf_args[0] = 0u;
    vsnprintf_args[1] = 0u;
    check(call_api(&vm, "_vsnprintf", vsnprintf_args, 4u) == 0xffffffffu &&
              vm.pending_status < 0,
          "CRT _vsnprintf safely handles a zero-sized output buffer");
    guest_memory[0x2c20u] = 'N';
    guest_memory[0x2c21u] = 'e';
    guest_memory[0x2c22u] = 'w';
    guest_memory[0x2c23u] = '\0';
    uint32_t set_title_args[] = {0x10000u, 0x2c20u};
    check(call_api(&vm, "SetWindowTextA", set_title_args, 2u) == 1u &&
              gui.title_count == 1u && gui.title[0] == 'N',
          "SetWindowTextA updates the host window title");
    uint32_t get_args[] = {0x2700u, 0u, 0u, 0u};
    const uint32_t startup_messages[] = {0x0001u, 0x0005u, 0x0018u, 0x000fu};
    for (uint32_t index = 0u; index < 4u; ++index) {
        check(call_api(&vm, "GetMessageA", get_args, 4u) == 1u &&
                  wvm_rd32(&vm, 0x2704u) == startup_messages[index],
              "GetMessageA returns queued window lifecycle messages");
    }
    uint32_t peek_args[] = {0x2700u, 0u, 0u, 0u, 0u};
    check(call_api(&vm, "PeekMessageA", peek_args, 5u) == 0u,
          "PeekMessageA returns immediately when the queue is empty");
    uint32_t quit_args[] = {7u};
    (void)call_api(&vm, "PostQuitMessage", quit_args, 1u);
    check(call_api(&vm, "PeekMessageA", peek_args, 5u) == 1u &&
              vm.gui_queue_count == 1u,
          "PeekMessageA preserves messages without PM_REMOVE");
    check(call_api(&vm, "GetMessageA", get_args, 4u) == 0u &&
              wvm_rd32(&vm, 0x2704u) == 0u &&
              wvm_rd32(&vm, 0x2708u) == 7u,
          "GetMessageA returns WM_QUIT and its exit code");

    wvm_wr32(&vm, message, 0x10000u);
    wvm_wr32(&vm, message + 4u, 0x0100u);
    wvm_wr32(&vm, message + 8u, 0x41u);
    wvm_wr32(&vm, message + 12u, 0x12345678u);
    wvm_wr32(&vm, dispatch_stack, api_return);
    wvm_wr32(&vm, dispatch_stack + 4u, message);
    vm.r[ESP] = dispatch_stack;
    vm.eip = vm.thunk_base + 2u * WVM_THUNK_STRIDE;

    wvm_api_dispatch(&vm, 2u);
    check(vm.gui_callback_active != 0u &&
              vm.eip == vm.gui_window_proc &&
              vm.r[ESP] == dispatch_stack - 20u,
          "DispatchMessageA enters the window procedure");
    check(wvm_rd32(&vm, vm.r[ESP]) ==
                  vm.thunk_base + WVM_GUI_RETURN_OFFSET &&
              wvm_rd32(&vm, vm.r[ESP] + 4u) == 0x10000u &&
              wvm_rd32(&vm, vm.r[ESP] + 8u) == 0x0100u &&
              wvm_rd32(&vm, vm.r[ESP] + 12u) == 0x41u &&
              wvm_rd32(&vm, vm.r[ESP] + 16u) == 0x12345678u,
          "WndProc receives its four Win32 arguments and return thunk");

    vm.r[ESP] = dispatch_stack - 24u;
    wvm_wr32(&vm, vm.r[ESP], callback_return);
    wvm_api_dispatch(&vm, 1u);
    check(vm.eip == callback_return &&
              vm.r[ESP] == dispatch_stack - 20u &&
              vm.gui_callback_active != 0u,
          "the first imported API remains callable inside WndProc");

    vm.r[ESP] = dispatch_stack;
    vm.eip = vm.thunk_base + WVM_GUI_RETURN_OFFSET;
    wvm_api_dispatch(&vm, WVM_MAX_THUNKS);
    check(vm.gui_callback_active == 0u &&
              vm.eip == api_return &&
              vm.r[ESP] == dispatch_stack + 8u,
          "WndProc return resumes DispatchMessageA correctly");

    vm.running = 1;
    vm.r[EAX] = 42u;
    vm.eip = vm.thunk_base;
    wvm_api_dispatch(&vm, 0u);
    check(vm.running == 0 && vm.exit_code == 42u,
          "the entrypoint return remains separate from the callback sentinel");

    puts("WinVM GUI API and callback regression test passed");
    return 0;
}
