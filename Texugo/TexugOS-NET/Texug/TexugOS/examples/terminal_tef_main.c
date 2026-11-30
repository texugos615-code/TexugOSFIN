#include <stdint.h>

#include "tef_syscalls.h"

#define COMMAND_SIZE (TEF_HTTP_URL_MAX + 5u)

static char command[COMMAND_SIZE];
static char response[TEF_HTTP_RESPONSE_MAX];

static int string_equals(const char *left, const char *right)
{
    uint32_t index = 0u;
    while (left[index] != '\0' && right[index] != '\0' &&
           left[index] == right[index]) {
        ++index;
    }
    return left[index] == '\0' && right[index] == '\0';
}

static int string_starts_with(const char *text, const char *prefix)
{
    while (*prefix != '\0') {
        if (*text++ != *prefix++) {
            return 0;
        }
    }
    return 1;
}

static void write_number(uint32_t value)
{
    char digits[10];
    uint32_t length = 0u;
    do {
        digits[length++] = (char)('0' + value % 10u);
        value /= 10u;
    } while (value != 0u);
    while (length != 0u) {
        tef_write_char(digits[--length]);
    }
}

static uint32_t read_command(void)
{
    uint32_t length = 0u;
    for (;;) {
        uint32_t character = tef_read_char();
        if (character == 0u) {
            tef_yield();
            continue;
        }
        if (character == '\n' || character == '\r') {
            tef_write_char('\n');
            command[length] = '\0';
            return length;
        }
        if (character == '\b') {
            if (length != 0u) {
                --length;
                tef_write_char('\b');
            }
            continue;
        }
        if (character >= ' ' && character <= '~' &&
            length + 1u < sizeof(command)) {
            command[length++] = (char)character;
            tef_write_char((char)character);
        }
    }
}

static void show_mouse(void)
{
    struct tef_mouse_state state;
    if (!tef_get_mouse_state(&state)) {
        tef_write_string("Mouse state unavailable.\n");
        return;
    }
    tef_write_string("Mouse x=");
    write_number(state.x);
    tef_write_string(" y=");
    write_number(state.y);
    tef_write_string(" buttons=");
    write_number(state.buttons);
    tef_write_char('\n');
}

static void fetch_url(const char *url)
{
    uint32_t response_length = 0u;
    if (url[0] == '\0' ||
        !tef_http_get(url, response, sizeof(response), &response_length)) {
        tef_write_string("HTTP GET failed.\n");
        return;
    }
    for (uint32_t index = 0u; index < response_length; ++index) {
        tef_write_char(response[index]);
    }
    tef_write_char('\n');
}

void terminal_tef_main(void)
{
    tef_write_string("TexugOS terminal TEF ready. Type help.\n");
    for (;;) {
        tef_write_string("> ");
        uint32_t length = read_command();
        if (string_equals(command, "exit")) {
            tef_exit(0u);
        } else if (string_equals(command, "clear")) {
            tef_clear_terminal();
        } else if (string_equals(command, "mouse")) {
            show_mouse();
        } else if (length > 4u && string_starts_with(command, "get ")) {
            fetch_url(command + 4u);
        } else if (string_equals(command, "help")) {
            tef_write_string(
                "Commands: clear, mouse, get URL, exit\n");
        } else if (length != 0u) {
            tef_write_string("Unknown command. Type help.\n");
        }
    }
}

void _start(void) __attribute__((section(".text.entry")));

void _start(void)
{
    terminal_tef_main();
}
