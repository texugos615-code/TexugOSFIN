#include <stdint.h>

static uint32_t gui_syscall(uint32_t number, uint32_t ebx,
                            uint32_t ecx, uint32_t edx,
                            uint32_t esi, uint32_t edi)
{
    uint32_t result;
    __asm__ volatile (
        "int $0x80"
        : "=a"(result)
        : "a"(number), "b"(ebx), "c"(ecx), "d"(edx), "S"(esi), "D"(edi)
        : "memory");
    return result;
}

static uint32_t rect(int32_t x, int32_t y, uint32_t width,
                     uint32_t height, uint32_t color)
{
    return gui_syscall(5u, (uint32_t)x, (uint32_t)y, width, height, color);
}

static uint32_t text(int32_t x, int32_t y, const char *value,
                     uint32_t color)
{
    return gui_syscall(6u, (uint32_t)x, (uint32_t)y,
                       (uint32_t)(uintptr_t)value, color, 0u);
}

static uint32_t present(void)
{
    return gui_syscall(7u, 0u, 0u, 0u, 0u, 0u);
}

static uint32_t begin_frame(void)
{
    return gui_syscall(9u, 0u, 0u, 0u, 0u, 0u);
}

static uint32_t read_key(void)
{
    return gui_syscall(4u, 0u, 0u, 0u, 0u, 0u);
}

static void yield_frame(void)
{
    for (volatile uint32_t index = 0u; index < 250000u; ++index) {
        __asm__ volatile ("pause");
    }
}

static void exit_app(void)
{
    (void)gui_syscall(2u, 0u, 0u, 0u, 0u, 0u);
    for (;;) {
        __asm__ volatile ("hlt");
    }
}

static uint32_t random_state = 0x534e414bu;

static uint32_t next_random(void)
{
    random_state = random_state * 1664525u + 1013904223u;
    return random_state;
}

struct point {
    uint8_t x;
    uint8_t y;
};

static struct point body[228];
static uint32_t length;
static struct point food;
static int8_t direction_x;
static int8_t direction_y;
static uint32_t score;
static uint32_t game_over;
static uint32_t paused;
static uint32_t last_tick;
static uint32_t ticks(void)
{
    return gui_syscall(8u, 0u, 0u, 0u, 0u, 0u);
}

static void place_food(void)
{
    for (uint32_t attempt = 0u; attempt < 228u; ++attempt) {
        uint32_t cell = next_random() % 228u;
        uint32_t x = cell % 19u;
        uint32_t y = cell / 19u;
        uint32_t occupied = 0u;
        for (uint32_t index = 0u; index < length; ++index) {
            if (body[index].x == x && body[index].y == y) {
                occupied = 1u;
                break;
            }
        }
        if (!occupied) {
            food.x = (uint8_t)x;
            food.y = (uint8_t)y;
            return;
        }
    }
    game_over = 1u;
}

static void reset(void)
{
    length = 3u;
    body[0].x = 9u;
    body[0].y = 6u;
    body[1].x = 8u;
    body[1].y = 6u;
    body[2].x = 7u;
    body[2].y = 6u;
    direction_x = 1;
    direction_y = 0;
    score = 0u;
    game_over = 0u;
    paused = 0u;
    random_state = ticks() ^ 0x534e414bu;
    last_tick = ticks();
    place_food();
}

static void update(void)
{
    uint32_t now = ticks();
    if (game_over || paused || (uint32_t)(now - last_tick) < 12u) {
        return;
    }
    last_tick = now;
    int32_t next_x = (int32_t)body[0].x + direction_x;
    int32_t next_y = (int32_t)body[0].y + direction_y;
    if (next_x < 0 || next_x >= 19 || next_y < 0 || next_y >= 12) {
        game_over = 1u;
        return;
    }
    uint32_t eating = (uint32_t)next_x == food.x &&
                      (uint32_t)next_y == food.y;
    uint32_t collision_length = eating ? length : length - 1u;
    for (uint32_t index = 0u; index < collision_length; ++index) {
        if (body[index].x == (uint32_t)next_x &&
            body[index].y == (uint32_t)next_y) {
            game_over = 1u;
            return;
        }
    }
    if (eating && length < 228u) {
        ++length;
    }
    for (uint32_t index = length - 1u; index != 0u; --index) {
        body[index] = body[index - 1u];
    }
    body[0].x = (uint8_t)next_x;
    body[0].y = (uint8_t)next_y;
    if (eating) {
        ++score;
        place_food();
    }
}

static void handle_key(uint32_t key)
{
    if ((key == 'r' || key == 'R') ||
        (key == ' ' && game_over)) {
        reset();
        return;
    }
    if (key == 'p' || key == 'P') {
        paused ^= 1u;
        last_tick = ticks();
        return;
    }
    if (game_over || paused) {
        return;
    }
    if ((key == 'w' || key == 'W') && direction_y == 0) {
        direction_x = 0;
        direction_y = -1;
    } else if ((key == 's' || key == 'S') && direction_y == 0) {
        direction_x = 0;
        direction_y = 1;
    } else if ((key == 'a' || key == 'A') && direction_x == 0) {
        direction_x = -1;
        direction_y = 0;
    } else if ((key == 'd' || key == 'D') && direction_x == 0) {
        direction_x = 1;
        direction_y = 0;
    }
}

void _start(void) __attribute__((section(".text.entry")));

void _start(void)
{
    reset();
    for (;;) {
        (void)begin_frame();
        update();
        rect(8, 8, 168u, 112u, 8u);
        rect(10, 10, 164u, 108u, 0u);
        rect(16u + (uint32_t)food.x * 8u,
             16u + (uint32_t)food.y * 8u, 6u, 6u, 12u);
        for (uint32_t index = 0u; index < length; ++index) {
            rect(16u + (uint32_t)body[index].x * 8u,
                 16u + (uint32_t)body[index].y * 8u,
                 6u, 6u, index == 0u ? 10u : 2u);
        }
        text(8, 0, "SNAKE", 15u);
        if (game_over) {
            text(50, 48, "GAME OVER", 12u);
        } else if (paused) {
            text(64, 48, "PAUSED", 14u);
        }
        if (!present()) {
            exit_app();
        }
        yield_frame();
        uint32_t key = read_key();
        if (key == 27u) {
            exit_app();
        }
        if (key != 0u) {
            handle_key(key);
        }
    }
}
