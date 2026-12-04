#include <stdint.h>

#include "console.h"
#include "desktop.h"
#include "fat32.h"
#include "frame_allocator.h"
#include "keyboard.h"
#include "mouse.h"
#include "network.h"
#include "paging.h"
#include "pit.h"
#include "tef.h"
#include "tef_syscalls.h"
#include "user_mode.h"

#define USER_PAGE_SIZE PAGING_USER_PAGE_SIZE
#define USER_CODE_MAX_PAGES PAGING_USER_CODE_PAGE_COUNT
#define USER_CODE_MAX_SIZE (USER_CODE_MAX_PAGES * USER_PAGE_SIZE)
#define USER_IDENTITY_LIMIT 0x04000000u
#define USER_CODE_VIRTUAL 0x80000000u
#define USER_STACK_VIRTUAL \
    (USER_CODE_VIRTUAL + USER_CODE_MAX_PAGES * USER_PAGE_SIZE)
#define USER_TEST_SYSCALL 1u
#define USER_TEST_RESULT 0x54455847u
#define USER_GUI_TEXT_MAX 80u
#define USER_TERMINAL_TEXT_MAX 256u

_Static_assert(TEF_BINARY_MAX_SIZE == USER_CODE_MAX_SIZE,
               "TEF size must match the user code mapping");
_Static_assert(TEF_HTTP_RESPONSE_MAX == NETWORK_HTTP_RESPONSE_MAX,
               "TEF HTTP response limit must match the network API");

extern const uint8_t user_test_program_start[];
extern const uint8_t user_test_program_end[];
extern const uint8_t user_probe_program_start[];
extern const uint8_t user_probe_program_end[];
extern void user_mode_enter(uint32_t entry, uint32_t stack,
                            uint32_t probe_address);
extern void user_mode_resume(void) __attribute__((noreturn));

static volatile uint32_t syscall_count;
static volatile uint32_t test_result;
static volatile uint32_t fault_vector;
static volatile uint32_t fault_error_code;
static volatile uint32_t fault_address;
static volatile uint32_t fault_eip;
static volatile uint32_t executable_code_mapped_size;
static volatile uint32_t probe_address;
static volatile uint32_t executable_active;
static volatile uint32_t executable_faulted;
static volatile uint32_t executable_cancelled;
static volatile uint32_t executable_exit_code;
static volatile uint32_t executable_graphical;
static volatile uint32_t executable_frame_count;
static volatile uint32_t executable_present_count;
static volatile uint32_t executable_diagnostic;
static char executable_diagnostic_text[96];
static char executable_http_response[TEF_HTTP_RESPONSE_MAX];
static uint32_t executable_code_frames[USER_CODE_MAX_PAGES];

static void copy_program(uint8_t *destination, const uint8_t *start,
                         const uint8_t *end)
{
    uint32_t size = (uint32_t)(end - start);
    for (uint32_t index = 0u; index < size; ++index) {
        destination[index] = start[index];
    }
}

static int user_range_valid(uint32_t address, uint32_t size)
{
    if (size == 0u) {
        return 0;
    }
    if (address >= USER_CODE_VIRTUAL &&
        address < USER_CODE_VIRTUAL + executable_code_mapped_size &&
        size <= USER_CODE_VIRTUAL + executable_code_mapped_size - address) {
        return 1;
    }
    if (address >= USER_STACK_VIRTUAL &&
        address < USER_STACK_VIRTUAL + USER_PAGE_SIZE &&
        size <= USER_STACK_VIRTUAL + USER_PAGE_SIZE - address) {
        return 1;
    }
    return 0;
}

static int copy_user_string_limit(char *destination, uint32_t address,
                                  uint32_t maximum)
{
    for (uint32_t index = 0u; index <= maximum; ++index) {
        if (index > UINT32_MAX - address ||
            !user_range_valid(address + index, 1u)) {
            return 0;
        }
        char character =
            *(const char *)(uintptr_t)(address + index);
        destination[index] = character;
        if (character == '\0') {
            return 1;
        }
    }
    return 0;
}

static int copy_to_user(uint32_t address, const void *source, uint32_t size)
{
    if (source == 0 || !user_range_valid(address, size)) {
        return 0;
    }
    uint8_t *destination = (uint8_t *)(uintptr_t)address;
    const uint8_t *bytes = (const uint8_t *)source;
    for (uint32_t index = 0u; index < size; ++index) {
        destination[index] = bytes[index];
    }
    return 1;
}

/* ---- TEF file access (read-only, root directory, *.PNG) ----------------
 * Kept tiny on purpose: the kernel payload has almost no spare bytes. The
 * FAT32 lookup compares plain names in the root directory only, so a name
 * containing '/' or '\\' simply never matches anything. */

#define USER_FILE_SCAN 256u

static struct fat32_entry executable_file_scan[USER_FILE_SCAN];

static int tef_name_is_png(const char *name)
{
    uint32_t length = 0u;
    while (name[length] != '\0') {
        ++length;
    }
    if (length < 5u || length > TEF_FILE_NAME_MAX) {
        return 0;
    }
    uint32_t tail = (uint32_t)(uint8_t)name[length - 4u] |
                    (uint32_t)(uint8_t)name[length - 3u] << 8 |
                    (uint32_t)(uint8_t)name[length - 2u] << 16 |
                    (uint32_t)(uint8_t)name[length - 1u] << 24;
    return (tail | 0x20202020u) == 0x676e702eu; /* ".png" */
}

/* Fills entries[] (user memory) with the PNG files of the root directory. */
static uint32_t tef_file_list_syscall(uint32_t address, uint32_t maximum)
{
    uint32_t count = 0u;
    uint32_t stored = 0u;
    if (maximum == 0u || maximum > TEF_FILE_LIST_MAX ||
        !user_range_valid(address,
                          maximum * (uint32_t)sizeof(struct tef_file_entry)) ||
        !fat32_list_page(fat32_root_cluster(), executable_file_scan,
                         USER_FILE_SCAN, 0u, &count)) {
        return 0u;
    }
    struct tef_file_entry *out = (struct tef_file_entry *)(uintptr_t)address;
    for (uint32_t index = 0u; index < count && stored < maximum; ++index) {
        const struct fat32_entry *entry = &executable_file_scan[index];
        if ((entry->attributes & FAT32_ATTRIBUTE_DIRECTORY) != 0u ||
            !tef_name_is_png(entry->name)) {
            continue;
        }
        uint32_t position = 0u;
        do {
            out[stored].name[position] = entry->name[position];
        } while (entry->name[position++] != '\0');
        out[stored++].size = entry->size;
    }
    return stored;
}

/* Reads a PNG file of the root directory straight into the app's memory. */
static uint32_t tef_file_read_syscall(uint32_t name_address,
                                      uint32_t buffer, uint32_t capacity,
                                      uint32_t size_address)
{
    char name[TEF_FILE_NAME_MAX + 1u];
    struct fat32_entry entry;
    uint32_t root = fat32_root_cluster();
    if (!user_range_valid(buffer, capacity) ||
        !user_range_valid(size_address, sizeof(uint32_t)) ||
        !copy_user_string_limit(name, name_address, TEF_FILE_NAME_MAX) ||
        !tef_name_is_png(name) || !fat32_find(root, name, &entry)) {
        return 0u;
    }
    *(uint32_t *)(uintptr_t)size_address = entry.size;
    if (entry.size > capacity) {
        return 0u;
    }
    /* Same pattern as HTTP_GET: let timer/keyboard/mouse IRQs run during the
     * (slow) disk read. */
    uint32_t read_size = 0u;
    __asm__ volatile ("sti" : : : "memory");
    int success = fat32_read_file(root, name, (void *)(uintptr_t)buffer,
                                  capacity, &read_size);
    __asm__ volatile ("cli" : : : "memory");
    return (uint32_t)success;
}

static void set_executable_diagnostic(uint32_t diagnostic,
                                     const char *text)
{
    executable_diagnostic = diagnostic;
    uint32_t index = 0u;
    while (index + 1u < sizeof(executable_diagnostic_text) &&
           text[index] != '\0') {
        executable_diagnostic_text[index] = text[index];
        ++index;
    }
    executable_diagnostic_text[index] = '\0';
}

void user_mode_diagnostic(char *buffer, uint32_t size)
{
    if (buffer == 0 || size == 0u) {
        return;
    }
    uint32_t index = 0u;
    while (index + 1u < size && executable_diagnostic_text[index] != '\0') {
        buffer[index] = executable_diagnostic_text[index];
        ++index;
    }
    buffer[index] = '\0';
}

uint32_t user_mode_diagnostic_vector(void)
{
    return fault_vector;
}

uint32_t user_mode_diagnostic_address(void)
{
    return fault_address;
}

uint32_t user_mode_diagnostic_error(void)
{
    return fault_error_code;
}

uint32_t user_mode_diagnostic_eip(void)
{
    return fault_eip;
}

int user_mode_was_cancelled(void)
{
    return executable_cancelled != 0u;
}

int user_mode_should_cancel_on_enter(void)
{
    return executable_active != 0u && executable_graphical != 0u;
}

void user_mode_cancel(void)
{
    if (executable_active == 0u) {
        return;
    }
    executable_cancelled = 1u;
    executable_exit_code = 0u;
    executable_active = 0u;
    user_mode_resume();
}

uint32_t user_mode_handle_syscall(uint32_t number, uint32_t argument1,
                                  uint32_t argument2, uint32_t argument3,
                                  uint32_t argument4, uint32_t argument5)
{
    if (executable_active != 0u) {
        if (executable_graphical != 0u && keyboard_take_enter_pressed()) {
            keyboard_discard_pending_input();
            user_mode_cancel();
        }
        executable_present_count +=
            number == TEF_SYSCALL_GUI_PRESENT ? 1u : 0u;
        executable_frame_count +=
            number == TEF_SYSCALL_GUI_BEGIN_FRAME ? 1u : 0u;
        if (number == TEF_SYSCALL_EXIT) {
            executable_exit_code = argument1;
            executable_active = 0u;
            user_mode_resume();
        }
        if (number == TEF_SYSCALL_WRITE_CHAR) {
            uint8_t character = (uint8_t)argument1;
            if ((character >= ' ' && character <= '~') ||
                character == '\n' || character == '\r') {
                console_write_character((char)character);
            }
            return 0u;
        }
        if (number == TEF_SYSCALL_READ_CHAR) {
            char character;
            return keyboard_read_character(&character)
                       ? (uint8_t)character : 0u;
        }
        if (number == TEF_SYSCALL_WRITE_STRING) {
            char text[USER_TERMINAL_TEXT_MAX + 1u];
            if (!copy_user_string_limit(text, argument1,
                                        USER_TERMINAL_TEXT_MAX)) {
                return 0u;
            }
            console_write(text);
            return 1u;
        }
        if (number == TEF_SYSCALL_CLEAR_TERMINAL) {
            if (executable_graphical != 0u) {
                return 0u;
            }
            console_clear();
            return 1u;
        }
        if (number == TEF_SYSCALL_TICKS) {
            return pit_ticks_read();
        }
        if (number == TEF_SYSCALL_YIELD) {
            __asm__ volatile ("sti\n\thlt\n\tcli" : : : "memory");
            return 0u;
        }
        if (number == TEF_SYSCALL_MOUSE_STATE) {
            if (!user_range_valid(argument1,
                                  sizeof(struct tef_mouse_state))) {
                return 0u;
            }
            struct mouse_state mouse;
            struct tef_mouse_state result;
            mouse_get_state(&mouse);
            result.packets = mouse.packets;
            result.x = mouse.x;
            result.y = mouse.y;
            result.buttons = mouse.buttons;
            return (uint32_t)copy_to_user(argument1, &result,
                                           sizeof(result));
        }
        if (number == TEF_SYSCALL_FILE_LIST) {
            return tef_file_list_syscall(argument1, argument2);
        }
        if (number == TEF_SYSCALL_FILE_READ) {
            return tef_file_read_syscall(argument1, argument2, argument3,
                                         argument4);
        }
        if (number == TEF_SYSCALL_HTTP_GET) {
            if (argument3 < 2u ||
                argument3 > sizeof(executable_http_response) ||
                !user_range_valid(argument2, argument3) ||
                !user_range_valid(argument4, sizeof(uint32_t))) {
                return 0u;
            }
            char url[TEF_HTTP_URL_MAX + 1u];
            if (!copy_user_string_limit(url, argument1,
                                        TEF_HTTP_URL_MAX)) {
                return 0u;
            }
            uint32_t response_length = 0u;
            if (!copy_to_user(argument4, &response_length,
                              sizeof(response_length))) {
                return 0u;
            }
            __asm__ volatile ("sti" : : : "memory");
            int success = network_http_get_url(
                url, executable_http_response, argument3, &response_length);
            __asm__ volatile ("cli" : : : "memory");
            if (!success ||
                !copy_to_user(argument2, executable_http_response,
                              response_length + 1u) ||
                !copy_to_user(argument4, &response_length,
                              sizeof(response_length))) {
                return 0u;
            }
            return 1u;
        }
        if (desktop_tef_is_active()) {
            executable_graphical = 1u;
            if (number == TEF_SYSCALL_GUI_READ_KEY) {
                char character;
                return keyboard_read_character(&character)
                           ? (uint8_t)character : 0u;
            }
            if (number == TEF_SYSCALL_GUI_MOUSE_LOCAL) {
                if (!user_range_valid(argument1,
                                      sizeof(struct tef_mouse_local))) {
                    return 0u;
                }
                struct tef_mouse_local result;
                if (!desktop_tef_mouse_local(&result.x, &result.y,
                                             &result.buttons,
                                             &result.click_x,
                                             &result.click_y,
                                             &result.clicked)) {
                    return 0u;
                }
                return (uint32_t)copy_to_user(argument1, &result,
                                               sizeof(result));
            }
            if (number == TEF_SYSCALL_GUI_FILL_RECT) {
                return (uint32_t)desktop_tef_draw_rect(
                    (int32_t)argument1, (int32_t)argument2, argument3,
                    argument4, (uint8_t)argument5);
            }
            if (number == TEF_SYSCALL_GUI_DRAW_TEXT) {
                char text[USER_GUI_TEXT_MAX + 1u];
                if (copy_user_string_limit(text, argument3,
                                           USER_GUI_TEXT_MAX)) {
                    return (uint32_t)desktop_tef_draw_text(
                        (int32_t)argument1, (int32_t)argument2, text,
                        (uint8_t)argument4);
                }
            }
            if (number == TEF_SYSCALL_GUI_PRESENT) {
                if (!desktop_tef_present()) {
                    executable_exit_code = 0u;
                    executable_active = 0u;
                    user_mode_resume();
                }
                return 1u;
            }
            if (number == TEF_SYSCALL_GUI_BEGIN_FRAME) {
                return (uint32_t)desktop_tef_begin_frame();
            }
        }
        set_executable_diagnostic(4u, "TEF called an invalid syscall");
        executable_exit_code = 1u;
        executable_active = 0u;
        user_mode_resume();
    }
    if (number == USER_TEST_SYSCALL && syscall_count == 0u) {
        ++syscall_count;
        return USER_TEST_RESULT;
    }
    if (number == TEF_SYSCALL_EXIT) {
        test_result = argument1;
        user_mode_resume();
    }

    test_result = 1u;
    user_mode_resume();
}

void user_mode_abort(uint32_t vector, uint32_t error_code, uint32_t eip)
{
    fault_vector = vector;
    fault_error_code = error_code;
    fault_eip = eip;
    fault_address = paging_fault_address();
    if (executable_active != 0u) {
        executable_faulted = 1u;
        if (vector == 14u) {
            set_executable_diagnostic(5u, "TEF page fault");
        } else if (vector == 13u) {
            set_executable_diagnostic(6u, "TEF general protection fault");
        } else {
            set_executable_diagnostic(7u, "TEF CPU exception");
        }
        executable_active = 0u;
        user_mode_resume();
    }
    test_result = vector == 14u && fault_address == probe_address &&
                          (error_code & 0x07u) == 0x05u
                      ? 0u
                      : 1u;
    user_mode_resume();
}

int user_mode_execute(const uint8_t *binary, uint32_t binary_size,
                      uint32_t entry_offset, uint32_t *exit_code)
{
    if (binary == 0 || exit_code == 0 || binary_size == 0u ||
        binary_size > TEF_BINARY_MAX_SIZE || entry_offset >= binary_size) {
        return 0;
    }

    uint32_t code_page_count =
        (binary_size + USER_PAGE_SIZE - 1u) / USER_PAGE_SIZE;
    uint32_t allocated_code_frames = 0u;
    for (; allocated_code_frames < code_page_count;
         ++allocated_code_frames) {
        executable_code_frames[allocated_code_frames] =
            frame_allocate_below(USER_IDENTITY_LIMIT);
        if (executable_code_frames[allocated_code_frames] == FRAME_INVALID) {
            break;
        }
    }
    if (allocated_code_frames != code_page_count) {
        for (uint32_t index = 0u; index < allocated_code_frames; ++index) {
            (void)frame_free(executable_code_frames[index]);
        }
        return 0;
    }

    uint32_t stack_frame = frame_allocate_below(USER_IDENTITY_LIMIT);
    if (stack_frame == FRAME_INVALID) {
        for (uint32_t index = 0u; index < code_page_count; ++index) {
            (void)frame_free(executable_code_frames[index]);
        }
        return 0;
    }

    uint32_t mapped_code_pages = 0u;
    for (; mapped_code_pages < code_page_count; ++mapped_code_pages) {
        uint8_t *code =
            (uint8_t *)(uintptr_t)executable_code_frames[mapped_code_pages];
        uint32_t binary_offset = mapped_code_pages * USER_PAGE_SIZE;
        for (uint32_t index = 0u; index < USER_PAGE_SIZE; ++index) {
            uint32_t source_index = binary_offset + index;
            code[index] = source_index < binary_size ? binary[source_index]
                                                     : 0u;
        }
        if (!paging_map_user_page(
                USER_CODE_VIRTUAL + binary_offset,
                executable_code_frames[mapped_code_pages], 1)) {
            break;
        }
    }
    if (mapped_code_pages != code_page_count) {
        for (uint32_t index = 0u; index < mapped_code_pages; ++index) {
            (void)paging_unmap_user_page(
                USER_CODE_VIRTUAL + index * USER_PAGE_SIZE);
        }
        (void)frame_free(stack_frame);
        for (uint32_t index = 0u; index < code_page_count; ++index) {
            (void)frame_free(executable_code_frames[index]);
        }
        return 0;
    }
    if (!paging_map_user_page(USER_STACK_VIRTUAL, stack_frame, 1)) {
        for (uint32_t index = 0u; index < code_page_count; ++index) {
            (void)paging_unmap_user_page(
                USER_CODE_VIRTUAL + index * USER_PAGE_SIZE);
        }
        (void)frame_free(stack_frame);
        for (uint32_t index = 0u; index < code_page_count; ++index) {
            (void)frame_free(executable_code_frames[index]);
        }
        return 0;
    }

    executable_faulted = 0u;
    executable_cancelled = 0u;
    executable_exit_code = 1u;
    executable_graphical = desktop_tef_is_active();
    executable_frame_count = 0u;
    executable_present_count = 0u;
    executable_diagnostic = 0u;
    executable_diagnostic_text[0] = '\0';
    fault_vector = 0u;
    fault_error_code = 0u;
    fault_address = 0u;
    fault_eip = 0u;
    executable_code_mapped_size = code_page_count * USER_PAGE_SIZE;
    keyboard_clear_enter_pressed();
    executable_active = 1u;
    user_mode_enter(USER_CODE_VIRTUAL + entry_offset,
                    USER_STACK_VIRTUAL + USER_PAGE_SIZE - 16u, 0u);
    executable_active = 0u;
    executable_code_mapped_size = 0u;
    *exit_code = executable_exit_code;

    int code_unmapped = 1;
    for (uint32_t index = 0u; index < code_page_count; ++index) {
        if (!paging_unmap_user_page(
                USER_CODE_VIRTUAL + index * USER_PAGE_SIZE)) {
            code_unmapped = 0;
        }
    }
    int stack_unmapped = paging_unmap_user_page(USER_STACK_VIRTUAL);
    int code_released = 1;
    for (uint32_t index = 0u; index < code_page_count; ++index) {
        if (!frame_free(executable_code_frames[index])) {
            code_released = 0;
        }
    }
    int stack_released = frame_free(stack_frame);
    return executable_faulted == 0u && code_unmapped && stack_unmapped &&
           code_released && stack_released;
}

int user_mode_self_test(void)
{
    uint32_t code_frame = frame_allocate();
    uint32_t stack_frame = frame_allocate();
    if (code_frame == FRAME_INVALID || stack_frame == FRAME_INVALID ||
        code_frame >= USER_IDENTITY_LIMIT ||
        stack_frame >= USER_IDENTITY_LIMIT ||
        (uint32_t)(user_test_program_end - user_test_program_start) >
            USER_PAGE_SIZE ||
        (uint32_t)(user_probe_program_end - user_probe_program_start) >
            USER_PAGE_SIZE) {
        if (code_frame != FRAME_INVALID) {
            (void)frame_free(code_frame);
        }
        if (stack_frame != FRAME_INVALID) {
            (void)frame_free(stack_frame);
        }
        console_write("Ring 3: user page allocation failed.\n");
        return 0;
    }

    uint8_t *code = (uint8_t *)(uintptr_t)code_frame;
    copy_program(code, user_test_program_start, user_test_program_end);
    if (!paging_set_user_page(code_frame, 1, 0) ||
        !paging_set_user_page(stack_frame, 1, 1)) {
        (void)paging_set_user_page(code_frame, 0, 0);
        (void)paging_set_user_page(stack_frame, 0, 0);
        (void)frame_free(code_frame);
        (void)frame_free(stack_frame);
        console_write("Ring 3: user page mapping failed.\n");
        return 0;
    }

    syscall_count = 0u;
    test_result = 1u;
    fault_vector = 0u;
    fault_error_code = 0u;
    fault_address = 0u;
    user_mode_enter(code_frame, stack_frame + USER_PAGE_SIZE - 16u, 0u);
    int passed = syscall_count == 1u && test_result == 0u;
    if (!passed) {
        console_write("Ring 3: syscall test failed; calls=");
        console_write_u32(syscall_count);
        console_write(", result=0x");
        console_write_hex32(test_result);
        console_write("\n");
    }

    if (passed) {
        copy_program(code, user_probe_program_start,
                     user_probe_program_end);
        test_result = 1u;
        fault_vector = 0u;
        fault_error_code = 0u;
        fault_address = 0u;
        probe_address = (uint32_t)(uintptr_t)&syscall_count;
        user_mode_enter(code_frame, stack_frame + USER_PAGE_SIZE - 16u,
                        probe_address);
        passed = test_result == 0u;
        if (!passed) {
            console_write("Ring 3: isolation test failed; vector=");
            console_write_u32(fault_vector);
            console_write(", error=0x");
            console_write_hex32(fault_error_code);
            console_write(", CR2=0x");
            console_write_hex32(fault_address);
            console_write("\n");
        }
    }

    int code_protected = paging_set_user_page(code_frame, 0, 0);
    int stack_protected = paging_set_user_page(stack_frame, 0, 0);
    int code_released = frame_free(code_frame);
    int stack_released = frame_free(stack_frame);
    if (!code_protected || !stack_protected ||
        !code_released || !stack_released) {
        console_write("Ring 3: user page cleanup failed.\n");
        return 0;
    }
    static const uint8_t exit_program[] = {
        0xb8u, 0x02u, 0x00u, 0x00u, 0x00u,
        0x31u, 0xdbu,
        0xcdu, 0x80u,
    };
    uint32_t exit_code = UINT32_MAX;
    if (passed &&
        (!user_mode_execute(exit_program, sizeof(exit_program), 0u,
                            &exit_code) ||
         exit_code != 0u)) {
        console_write("Ring 3: executable loader self-test failed.\n");
        passed = 0;
    }
    /* In .bss (zeroed at boot) instead of a 4 KiB const array: the payload
     * has to fit in 512 sectors. First page jumps to the second, which
     * runs the same exit program as above. */
    static uint8_t multi_page_program[USER_PAGE_SIZE + 9u];
    multi_page_program[0] = 0xe9u;
    multi_page_program[1] = 0xfbu;
    multi_page_program[2] = 0x0fu;
    for (uint32_t index = 0u; index < sizeof(exit_program); ++index) {
        multi_page_program[USER_PAGE_SIZE + index] = exit_program[index];
    }
    if (passed &&
        (!user_mode_execute(multi_page_program, sizeof(multi_page_program),
                            0u, &exit_code) ||
         exit_code != 0u)) {
        console_write("Ring 3: multi-page executable self-test failed.\n");
        passed = 0;
    }
    return passed;
}