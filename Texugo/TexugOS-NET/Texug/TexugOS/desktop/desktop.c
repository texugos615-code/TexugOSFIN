#include <stdint.h>

#include "apps.h"
#include "console.h"
#include "desktop.h"
#include "keyboard.h"
#include "mouse.h"
#include "pit.h"
#include "rtc.h"
#include "shell.h"
#include "terminal.h"
#include "user_mode.h"
#include "video.h"

#define WINVM_WINDOW 9u
#define WINDOW_COUNT 10u
#define DESKTOP_APP_COUNT 9u
#define WINVM_DRAW_COMMAND_MAX 96u
#define WINVM_DRAW_TEXT_SIZE 96u
#define TASKBAR_Y 184
#define WINDOW_MIN_WIDTH 112u
#define WINDOW_MIN_HEIGHT 72u
#define WINDOW_DEFAULT_WIDTH 248u
#define WINDOW_DEFAULT_HEIGHT 138u
#define WINDOW_CASCADE_COUNT 5u
#define DESKTOP_RENDER_INTERVAL_TICKS 2u
#define TASK_BUTTON_X 44
#define TASK_BUTTON_PITCH 24u
#define TASK_BUTTON_WIDTH 23u
#define TERMINAL_WINDOW 8u
#define MENU_ROW_PITCH 18
#define ICON_COLUMN_PITCH 72
#define ICON_ROW_PITCH 40

struct desktop_window {
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    uint8_t open;
    uint8_t minimized;
    uint8_t maximized;
};

struct winvm_draw_command {
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
    uint8_t color;
    uint8_t is_text;
    char text[WINVM_DRAW_TEXT_SIZE];
};

enum drag_mode {
    DRAG_NONE,
    DRAG_TITLE,
    DRAG_RESIZE
};

static const char *const window_titles[WINDOW_COUNT] = {
    "Files", "Settings", "Browser", "Arena", "Notepad", "Snake", "Tetris",
    "Paint", "Terminal", "Windows app",
};
static const char *const task_titles[WINDOW_COUNT] = {
    "File", "Set", "Web", "Game", "Note", "Snake", "Tetris", "Paint",
    "Term", "Win32",
};
static struct desktop_window windows[WINDOW_COUNT];
static uint32_t task_order[WINDOW_COUNT];
static uint32_t task_order_count;
static int32_t active_window = -1;
static uint8_t menu_open;
static uint8_t return_to_shell_requested;
static uint8_t desktop_active;
static uint8_t tef_app_running;
static uint8_t tef_previous_buttons;
static char tef_app_name[32];
static uint16_t tef_app_name_length;
static int32_t tef_app_window;
static uint32_t window_placement_sequence;
static uint32_t last_render_tick;
static enum drag_mode dragging;
static int32_t hovered_icon = -1;
static int32_t drag_offset_x;
static int32_t drag_offset_y;
static struct winvm_draw_command winvm_draw_commands[WINVM_DRAW_COMMAND_MAX];
static uint32_t winvm_draw_command_count;
static uint8_t winvm_bitmap[VIDEO_WIDTH * VIDEO_HEIGHT];
static uint32_t winvm_bitmap_width;
static uint32_t winvm_bitmap_height;
static uint32_t winvm_bitmap_x;
static uint32_t winvm_bitmap_y;
static uint32_t winvm_bitmap_dest_width;
static uint32_t winvm_bitmap_dest_height;
static uint8_t winvm_bitmap_valid;
static char winvm_window_title[48];
static int32_t winvm_previous_window = -1;
static uint8_t winvm_started_desktop;
static uint8_t winvm_previous_mouse_buttons;
static uint32_t winvm_previous_mouse_x;
static uint32_t winvm_previous_mouse_y;
static void desktop_idle_refresh(void);

static int start_desktop(void)
{
    if (desktop_active != 0u) {
        return 1;
    }
    for (uint32_t index = 0u; index < WINDOW_COUNT; ++index) {
        windows[index] = (struct desktop_window){0};
    }
    task_order_count = 0u;
    active_window = -1;
    menu_open = 0u;
    return_to_shell_requested = 0u;
    window_placement_sequence = 0u;
    dragging = DRAG_NONE;
    hovered_icon = -1;
    desktop_apps_initialize();
    if (!video_set_graphics_mode()) {
        return 0;
    }
    desktop_active = 1u;
    shell_set_idle_hook(desktop_idle_refresh);
    return 1;
}

static void add_task(uint32_t window_index)
{
    for (uint32_t slot = 0u; slot < task_order_count; ++slot) {
        if (task_order[slot] == window_index) {
            return;
        }
    }
    if (task_order_count < WINDOW_COUNT) {
        task_order[task_order_count++] = window_index;
    }
}

static void remove_task(uint32_t window_index)
{
    for (uint32_t slot = 0u; slot < task_order_count; ++slot) {
        if (task_order[slot] != window_index) {
            continue;
        }
        for (; slot + 1u < task_order_count; ++slot) {
            task_order[slot] = task_order[slot + 1u];
        }
        --task_order_count;
        return;
    }
}

static int32_t task_window_at(uint32_t x)
{
    if (x < (uint32_t)TASK_BUTTON_X) {
        return -1;
    }
    uint32_t offset = x - (uint32_t)TASK_BUTTON_X;
    uint32_t slot = offset / TASK_BUTTON_PITCH;
    if (slot >= task_order_count ||
        offset % TASK_BUTTON_PITCH >= TASK_BUTTON_WIDTH) {
        return -1;
    }
    return (int32_t)task_order[slot];
}

static int32_t clamp(int32_t value, int32_t minimum, int32_t maximum)
{
    if (value < minimum) {
        return minimum;
    }
    if (value > maximum) {
        return maximum;
    }
    return value;
}

/* Icones simples feitos de retangulos: usados so quando o modo de video
 * de alta resolucao (VBE 640x480) nao esta disponivel. */
static void draw_legacy_icon(uint32_t index, int32_t icon_x, int32_t y)
{
    if (index == 0u) {
        video_fill_rect(icon_x + 4, y + 7, 13u, 5u, 14u);
        video_fill_rect(icon_x + 2, y + 11, 28u, 14u, 6u);
        video_fill_rect(icon_x + 8, y + 8, 17u, 15u, 15u);
        video_fill_rect(icon_x + 10, y + 11, 12u, 1u, 9u);
        video_fill_rect(icon_x + 10, y + 14, 10u, 1u, 9u);
        video_fill_rect(icon_x + 2, y + 18, 28u, 7u, 14u);
        video_fill_rect(icon_x + 3, y + 18, 26u, 1u, 15u);
    } else if (index == 1u) {
        video_fill_rect(icon_x + 13, y + 3, 6u, 5u, 7u);
        video_fill_rect(icon_x + 13, y + 21, 6u, 5u, 7u);
        video_fill_rect(icon_x + 3, y + 12, 5u, 6u, 7u);
        video_fill_rect(icon_x + 24, y + 12, 5u, 6u, 7u);
        video_fill_circle(icon_x + 16, y + 15, 12u, 0u);
        video_fill_circle(icon_x + 16, y + 15, 9u, 7u);
        video_fill_rect(icon_x + 15, y + 5, 3u, 20u, 7u);
        video_fill_rect(icon_x + 6, y + 14, 20u, 3u, 7u);
        video_fill_circle(icon_x + 16, y + 15, 4u, 0u);
        video_fill_circle(icon_x + 16, y + 15, 2u, 11u);
    } else if (index == 2u) {
        video_fill_circle(icon_x + 16, y + 15, 13u, 0u);
        video_fill_circle(icon_x + 16, y + 15, 11u, 9u);
        video_fill_rect(icon_x + 6, y + 10, 20u, 1u, 15u);
        video_fill_rect(icon_x + 5, y + 14, 22u, 2u, 15u);
        video_fill_rect(icon_x + 7, y + 19, 18u, 1u, 15u);
        video_fill_rect(icon_x + 15, y + 5, 2u, 20u, 15u);
        video_fill_rect(icon_x + 10, y + 7, 2u, 4u, 10u);
        video_fill_rect(icon_x + 21, y + 18, 3u, 4u, 10u);
    } else if (index == 3u) {
        video_fill_circle(icon_x + 8, y + 16, 8u, 0u);
        video_fill_circle(icon_x + 24, y + 16, 8u, 0u);
        video_fill_rect(icon_x + 8, y + 8, 16u, 17u, 0u);
        video_fill_circle(icon_x + 8, y + 16, 6u, 7u);
        video_fill_circle(icon_x + 24, y + 16, 6u, 7u);
        video_fill_rect(icon_x + 8, y + 10, 16u, 13u, 7u);
        video_fill_rect(icon_x + 5, y + 15, 7u, 2u, 15u);
        video_fill_rect(icon_x + 8, y + 12, 2u, 8u, 15u);
        video_fill_circle(icon_x + 23, y + 14, 2u, 4u);
        video_fill_circle(icon_x + 27, y + 18, 2u, 14u);
    } else if (index == 4u) {
        video_fill_rect(icon_x + 6, y + 3, 21u, 24u, 0u);
        video_fill_rect(icon_x + 8, y + 4, 17u, 21u, 15u);
        video_fill_rect(icon_x + 11, y + 8, 11u, 1u, 9u);
        video_fill_rect(icon_x + 11, y + 12, 11u, 1u, 9u);
        video_fill_rect(icon_x + 11, y + 16, 8u, 1u, 9u);
        video_fill_rect(icon_x + 20, y + 18, 8u, 3u, 4u);
        video_fill_rect(icon_x + 24, y + 14, 3u, 8u, 4u);
    } else if (index == 5u) {
        video_fill_rect(icon_x + 5, y + 5, 23u, 18u, 0u);
        video_fill_rect(icon_x + 8, y + 8, 6u, 6u, 10u);
        video_fill_rect(icon_x + 14, y + 8, 6u, 6u, 2u);
        video_fill_rect(icon_x + 20, y + 8, 6u, 6u, 2u);
        video_fill_rect(icon_x + 20, y + 15, 5u, 5u, 12u);
    } else if (index == 6u) {
        video_fill_rect(icon_x + 7, y + 4, 20u, 22u, 0u);
        video_fill_rect(icon_x + 8, y + 5, 6u, 6u, 11u);
        video_fill_rect(icon_x + 14, y + 5, 6u, 6u, 11u);
        video_fill_rect(icon_x + 14, y + 11, 6u, 6u, 14u);
        video_fill_rect(icon_x + 20, y + 11, 6u, 6u, 14u);
        video_fill_rect(icon_x + 8, y + 17, 6u, 6u, 9u);
        video_fill_rect(icon_x + 14, y + 17, 6u, 6u, 9u);
    } else if (index == 8u) {
        video_fill_rect(icon_x + 3, y + 5, 26u, 21u, 0u);
        video_fill_rect(icon_x + 4, y + 6, 24u, 19u, 1u);
        video_fill_rect(icon_x + 7, y + 10, 5u, 1u, 10u);
        video_fill_rect(icon_x + 9, y + 11, 2u, 1u, 10u);
        video_fill_rect(icon_x + 7, y + 12, 5u, 1u, 10u);
        video_fill_rect(icon_x + 14, y + 17, 8u, 2u, 10u);
    } else {
        video_fill_rect(icon_x + 9, y + 4, 15u, 19u, 0u);
        video_fill_rect(icon_x + 11, y + 7, 11u, 13u, 15u);
        video_fill_rect(icon_x + 15, y + 3, 4u, 5u, 4u);
        video_fill_rect(icon_x + 8, y + 21, 17u, 3u, 8u);
    }
}

/* Grade de icones: os 8 primeiros em 2 colunas x 4 linhas; o Terminal
 * (indice 8) abre a terceira coluna. */
static void icon_cell(uint32_t index, uint32_t *column, uint32_t *row)
{
    if (index < 8u) {
        *column = index % 2u;
        *row = index / 2u;
    } else {
        *column = 2u;
        *row = index - 8u;
    }
}

static void draw_icon(uint32_t index)
{
    uint32_t column;
    uint32_t row;
    icon_cell(index, &column, &row);
    int32_t tile_x = 8 + (int32_t)column * ICON_COLUMN_PITCH;
    int32_t y = 12 + (int32_t)row * ICON_ROW_PITCH;
    if (!video_draw_app_icon(index, tile_x + 34, y + 15,
                             (int32_t)index == hovered_icon)) {
        draw_legacy_icon(index, tile_x + 18, y);
    }

    video_draw_text_centered(tile_x, y + 31, 68u, 11u,
                             window_titles[index], 15u);
}

/* Botao do painel: cinza-azulado normal, azul quando ativo. */
static void draw_panel_button(int32_t x, int32_t y, uint32_t width,
                              uint32_t height, const char *label,
                              int active)
{
    video_draw_panel(x, y, width, height, active ? 9u : 2u,
                     active ? 11u : 8u, 2u);
    video_draw_text_centered(x, y, width, height, label, 15u);
}

static void fit_taskbar_title(const char *title, char *visible,
                              uint32_t visible_size)
{
    uint32_t index = 0u;
    uint32_t max_text_width = TASK_BUTTON_WIDTH - 4u;
    while (title[index] != '\0' && index + 1u < visible_size) {
        visible[index] = title[index];
        visible[index + 1u] = '\0';
        uint32_t next_width = video_text_width(visible);
        if (next_width > max_text_width) {
            visible[index] = '\0';
            break;
        }
        ++index;
    }
    visible[index] = '\0';
}

static void draw_wallpaper(void)
{
    /* Fundo liso, uma unica cor. */
    video_fill_rect(0, 0, VIDEO_WIDTH, (uint32_t)TASKBAR_Y, 3u);

    for (uint32_t index = 0; index < DESKTOP_APP_COUNT; ++index) {
        draw_icon(index);
    }

    /* Painel inferior. */
    video_fill_rect(0, TASKBAR_Y, VIDEO_WIDTH, VIDEO_HEIGHT - TASKBAR_Y, 1u);
    video_draw_hline(0, TASKBAR_Y, VIDEO_WIDTH, 8u);
    draw_panel_button(5, TASKBAR_Y + 2, 34u, 14u, "Menu", menu_open);

    for (uint32_t slot = 0u; slot < task_order_count; ++slot) {
        uint32_t index = task_order[slot];
        if (windows[index].open) {
            int32_t button_x =
                TASK_BUTTON_X + (int32_t)(slot * TASK_BUTTON_PITCH);
            const char *title = task_titles[index];
            if (tef_app_running != 0u &&
                (int32_t)index == tef_app_window &&
                tef_app_name_length != 0u) {
                title = tef_app_name;
            }
            char visible_title[sizeof(tef_app_name)];
            fit_taskbar_title(title, visible_title, sizeof(visible_title));
            draw_panel_button(button_x, TASKBAR_Y + 2, TASK_BUTTON_WIDTH, 14u,
                              visible_title,
                              (int32_t)index == active_window);
        }
    }

    struct rtc_datetime datetime;
    char clock_text[6] = {'-', '-', ':', '-', '-', '\0'};
    if (rtc_read_datetime(&datetime)) {
        clock_text[0] = (char)('0' + datetime.hour / 10u);
        clock_text[1] = (char)('0' + datetime.hour % 10u);
        clock_text[3] = (char)('0' + datetime.minute / 10u);
        clock_text[4] = (char)('0' + datetime.minute % 10u);
    }
    video_draw_text_middle(316 - (int32_t)video_text_width(clock_text),
                           TASKBAR_Y, VIDEO_HEIGHT - TASKBAR_Y,
                           clock_text, 15u);
}

static void draw_window(uint32_t index)
{
    struct desktop_window *window = &windows[index];
    if (!window->open || window->minimized) {
        return;
    }

    int32_t x = window->x;
    int32_t y = window->y;
    uint32_t width = window->width;
    uint32_t height = window->height;
    int active = (int32_t)index == active_window;
    uint8_t frame = active ? 9u : 7u;   /* barra de titulo e moldura */
    uint8_t edge = active ? 2u : 8u;    /* borda de 1 pixel */
    uint8_t ink = active ? 15u : 1u;    /* texto do titulo */

    /* Moldura lisa e sem sombra, com borda fina e cantos suaves. */
    video_draw_panel(x, y, width, height, frame, edge, 3u);
    const char *title = index == WINVM_WINDOW &&
                                winvm_window_title[0] != '\0'
                            ? winvm_window_title : window_titles[index];
    if (tef_app_running != 0u && (int32_t)index == active_window &&
        tef_app_name_length != 0u) {
        title = tef_app_name;
    }
    video_draw_text_middle(x + 7, y + 1, 14u, title, ink);

    /* Botoes: minimizar, maximizar, fechar. */
    int32_t minimize_x = x + (int32_t)width - 36;
    int32_t maximize_x = x + (int32_t)width - 24;
    int32_t close_x = x + (int32_t)width - 12;
    video_draw_panel(minimize_x, y + 3, 10u, 9u, 7u, edge, 2u);
    video_fill_rect(minimize_x + 2, y + 8, 6u, 1u, 1u);
    video_draw_panel(maximize_x, y + 3, 10u, 9u, 7u, edge, 2u);
    video_draw_frame(maximize_x + 2, y + 5, 6u, 5u, 1u);
    video_draw_panel(close_x, y + 3, 10u, 9u, 4u, edge, 2u);
    video_draw_cross(close_x, y + 3, 10u, 9u, 15u);

    /* Area do aplicativo, com borda propria. */
    video_fill_rect(x + 3, y + 17, width - 6u, height - 20u, 15u);
    if (index == WINVM_WINDOW) {
        if (winvm_bitmap_valid != 0u) {
            uint32_t client_width = width - 6u;
            uint32_t client_height = height - 20u;
            uint32_t bitmap_width = winvm_bitmap_dest_width;
            uint32_t bitmap_height = winvm_bitmap_dest_height;
            if (winvm_bitmap_x < client_width &&
                winvm_bitmap_y < client_height) {
                if (bitmap_width > client_width - winvm_bitmap_x) {
                    bitmap_width = client_width - winvm_bitmap_x;
                }
                if (bitmap_height > client_height - winvm_bitmap_y) {
                    bitmap_height = client_height - winvm_bitmap_y;
                }
                video_draw_indexed_bitmap_scaled(
                    x + 3 + (int32_t)winvm_bitmap_x,
                    y + 17 + (int32_t)winvm_bitmap_y, bitmap_width,
                    bitmap_height, winvm_bitmap, winvm_bitmap_width,
                    winvm_bitmap_height, winvm_bitmap_width);
            }
        }
        for (uint32_t command_index = 0u;
             command_index < winvm_draw_command_count; ++command_index) {
            const struct winvm_draw_command *command =
                &winvm_draw_commands[command_index];
            if (command->is_text != 0u) {
                video_draw_text(x + 3 + command->x, y + 17 + command->y,
                                command->text, command->color);
            } else {
                video_fill_rect(x + 3 + command->x, y + 17 + command->y,
                                command->width, command->height,
                                command->color);
            }
        }
    } else if (tef_app_running == 0u || (int32_t)index != active_window) {
        desktop_app_draw(index, x + 3, y + 17,
                         width - 6u, height - 20u);
    }
    video_draw_frame(x + 3, y + 17, width - 6u, height - 20u, edge);

    /* Alca de redimensionar: tres pontos na moldura. */
    for (int32_t dot = 0; dot < 3; ++dot) {
        video_fill_rect(x + (int32_t)width - 9 + dot * 2,
                        y + (int32_t)height - 2, 1u, 1u, ink);
    }
}

static void draw_start_menu(void)
{
    if (!menu_open) {
        return;
    }
    video_draw_panel(4, 48, 136u, 112u, 15u, 8u, 3u);
    video_draw_text_middle(12, 50, 14u, "TexugOS", 9u);
    video_draw_hline(8, 64, 124u, 7u);
    for (uint32_t index = 0u; index < WINDOW_COUNT; ++index) {
        uint32_t column = index % 2u;
        uint32_t row = index / 2u;
        video_draw_button(8 + (int32_t)column * 64,
                          66 + (int32_t)row * MENU_ROW_PITCH, 60u, 16u,
                          window_titles[index], 2u, 15u);
    }
}

static void draw_cursor(uint32_t x, uint32_t y)
{
    video_draw_mouse_cursor((int32_t)x, (int32_t)y);
}

static void set_default_window(uint32_t index,
                               struct desktop_window *window)
{
    window->width = WINDOW_DEFAULT_WIDTH;
    window->height = WINDOW_DEFAULT_HEIGHT;
    if (index == 5u && tef_app_running == 0u && tef_app_name_length == 4u &&
        tef_app_name[0] == 'C' && tef_app_name[1] == 'a' &&
        tef_app_name[2] == 'l' && tef_app_name[3] == 'c') {
        /* Calculadora grafica: janela maior (area util 214x144). */
        window->width = 220u;
        window->height = 164u;
    }
    if (index == TERMINAL_WINDOW) {
        /* Mais largo e alto: cabe o ASCII do texugo (38 colunas). */
        window->width = 292u;
        window->height = 164u;
    }
    int32_t max_x = (int32_t)VIDEO_WIDTH - (int32_t)window->width;
    int32_t max_y = TASKBAR_Y - (int32_t)window->height;
    uint32_t position = window_placement_sequence++ % WINDOW_CASCADE_COUNT;
    window->x = 22 + (max_x - 22) * (int32_t)position /
                          (int32_t)(WINDOW_CASCADE_COUNT - 1u);
    window->y = 18 + (max_y - 18) * (int32_t)position /
                          (int32_t)(WINDOW_CASCADE_COUNT - 1u);
}

static void draw_desktop(uint32_t mouse_x, uint32_t mouse_y)
{
    draw_wallpaper();
    for (uint32_t index = 0; index < WINDOW_COUNT; ++index) {
        if ((int32_t)index != active_window) {
            draw_window(index);
        }
    }
    if (active_window >= 0) {
        draw_window((uint32_t)active_window);
    }
    draw_start_menu();
    draw_cursor(mouse_x, mouse_y);
}

static void open_window(uint32_t index)
{
    if (index >= WINDOW_COUNT) {
        return;
    }
    struct desktop_window *window = &windows[index];
    int was_open = window->open != 0u;
    window->open = 1u;
    window->minimized = 0u;
    if (!was_open && !window->maximized) {
        set_default_window(index, window);
    }
    add_task(index);
    active_window = (int32_t)index;
    menu_open = 0u;
}

static int window_contains_point(const struct desktop_window *window,
                                 uint32_t x, uint32_t y)
{
    return window->open && !window->minimized &&
           (int32_t)x >= window->x && (int32_t)y >= window->y &&
           (int32_t)x < window->x + (int32_t)window->width &&
           (int32_t)y < window->y + (int32_t)window->height;
}

static int32_t hit_test_window(uint32_t x, uint32_t y)
{
    if (active_window >= 0 &&
        window_contains_point(&windows[(uint32_t)active_window], x, y)) {
        return active_window;
    }

    for (uint32_t index = WINDOW_COUNT; index != 0u; --index) {
        uint32_t candidate = index - 1u;
        if ((int32_t)candidate != active_window &&
            window_contains_point(&windows[candidate], x, y)) {
            return (int32_t)candidate;
        }
    }
    return -1;
}

/* Icone da area de trabalho sob o ponteiro (mesma regiao do clique). */
static int32_t icon_index_at(uint32_t x, uint32_t y)
{
    if (x >= 8u && x < 8u + 3u * (uint32_t)ICON_COLUMN_PITCH &&
        y >= 12u && y < 172u) {
        uint32_t column = (x - 8u) / (uint32_t)ICON_COLUMN_PITCH;
        uint32_t row = (y - 12u) / (uint32_t)ICON_ROW_PITCH;
        uint32_t index = column < 2u ? row * 2u + column : 8u + row;
        if (index < DESKTOP_APP_COUNT) {
            return (int32_t)index;
        }
    }
    return -1;
}

static void handle_click(uint32_t x, uint32_t y)
{
    if (y >= (uint32_t)TASKBAR_Y && x >= 5u && x < 40u) {
        menu_open ^= 1u;
        return;
    }
    if (menu_open) {
        if (x >= 8u && x < 132u && y >= 66u &&
            y < 66u + 5u * (uint32_t)MENU_ROW_PITCH) {
            uint32_t column = x < 70u ? 0u : 1u;
            uint32_t row = (y - 66u) / (uint32_t)MENU_ROW_PITCH;
            uint32_t index = row * 2u + column;
            if (index < DESKTOP_APP_COUNT) {
                open_window(index);
            }
        }
        menu_open = 0u;
        return;
    }

    int32_t hit_window = hit_test_window(x, y);
    if (hit_window >= 0) {
        uint32_t index = (uint32_t)hit_window;
        struct desktop_window *window = &windows[index];
        active_window = (int32_t)index;
        int32_t local_x = (int32_t)x - window->x;
        int32_t local_y = (int32_t)y - window->y;
        if (local_y < 15 && local_x >= (int32_t)window->width - 14) {
            window->open = 0u;
            remove_task(index);
            active_window = -1;
        } else if (local_y < 15 && local_x >= (int32_t)window->width - 25) {
            window->maximized ^= 1u;
            if (window->maximized) {
                window->x = 0;
                window->y = 15;
                window->width = VIDEO_WIDTH;
                window->height = 166u;
            } else {
                set_default_window(index, window);
            }
        } else if (local_y < 15 &&
                   local_x >= (int32_t)window->width - 36) {
            window->minimized = 1u;
            active_window = -1;
        } else if (local_y < 15) {
            dragging = DRAG_TITLE;
            drag_offset_x = local_x;
            drag_offset_y = local_y;
        } else if (local_x >= (int32_t)window->width - 10 &&
                   local_y >= (int32_t)window->height - 10) {
            dragging = DRAG_RESIZE;
            drag_offset_x = (int32_t)x;
            drag_offset_y = (int32_t)y;
        } else if (tef_app_running == 0u ||
                   index != (uint32_t)tef_app_window) {
            desktop_app_handle_click(index, local_x, local_y,
                                     window->width, window->height);
        }
        return;
    }

    int32_t clicked_icon = icon_index_at(x, y);
    if (clicked_icon >= 0) {
        open_window((uint32_t)clicked_icon);
        return;
    }

    if (y >= (uint32_t)TASKBAR_Y) {
        int32_t index = task_window_at(x);
        if (index >= 0 && windows[(uint32_t)index].open) {
            uint32_t task_index = (uint32_t)index;
            windows[task_index].minimized = 0u;
            active_window = index;
        }
    }
}

static void update_drag(uint32_t x, uint32_t y, uint32_t buttons)
{
    if ((buttons & 1u) == 0u) {
        dragging = DRAG_NONE;
        return;
    }
    if (active_window < 0 || dragging == DRAG_NONE) {
        return;
    }

    struct desktop_window *window = &windows[(uint32_t)active_window];
    if (dragging == DRAG_TITLE) {
        window->x = clamp((int32_t)x - drag_offset_x,
                          0, (int32_t)VIDEO_WIDTH - (int32_t)window->width);
        window->y = clamp((int32_t)y - drag_offset_y,
                          15, TASKBAR_Y - (int32_t)window->height);
    } else {
        window->width = (uint32_t)clamp((int32_t)x - window->x + 1,
                                        (int32_t)WINDOW_MIN_WIDTH,
                                        (int32_t)VIDEO_WIDTH - window->x);
        window->height = (uint32_t)clamp((int32_t)y - window->y + 1,
                                         (int32_t)WINDOW_MIN_HEIGHT,
                                         TASKBAR_Y - window->y);
    }
}

static void update_tef_pointer(uint32_t x, uint32_t y, uint8_t buttons)
{
    struct desktop_window *window = &windows[(uint32_t)tef_app_window];
    if ((buttons & 1u) != 0u && (tef_previous_buttons & 1u) == 0u) {
        if (window_contains_point(window, x, y)) {
            handle_click(x, y);
        } else if (y >= (uint32_t)TASKBAR_Y) {
            if (task_window_at(x) == tef_app_window) {
                handle_click(x, y);
            }
        }
    }
    if (active_window == tef_app_window && window->open &&
        !window->minimized) {
        update_drag(x, y, buttons);
    } else if ((buttons & 1u) == 0u) {
        dragging = DRAG_NONE;
    }
    tef_previous_buttons = buttons;
}

static void exit_to_shell(void)
{
    shell_set_idle_hook(0);
    desktop_active = 0u;
    (void)video_set_text_mode();
    console_clear();
    console_write("Returned from TexugOS Desktop.\n");
}

static void read_pointer(struct mouse_state *mouse, uint32_t *x, uint32_t *y)
{
    mouse_get_state(mouse);
    uint32_t mouse_x = mouse->x * desktop_app_mouse_sensitivity() / 2u;
    uint32_t mouse_y = mouse->y;
    if (mouse_x >= VIDEO_WIDTH) {
        mouse_x = VIDEO_WIDTH - 1u;
    }
    if (mouse_y >= VIDEO_HEIGHT) {
        mouse_y = VIDEO_HEIGHT - 1u;
    }
    *x = mouse_x;
    *y = mouse_y;
}

static void draw_frame(uint32_t mouse_x, uint32_t mouse_y)
{
    hovered_icon = (!menu_open && dragging == DRAG_NONE &&
                    hit_test_window(mouse_x, mouse_y) < 0)
                       ? icon_index_at(mouse_x, mouse_y) : -1;
    draw_desktop(mouse_x, mouse_y);
}

static void render_frame(uint32_t mouse_x, uint32_t mouse_y)
{
    draw_frame(mouse_x, mouse_y);
    video_present();
    last_render_tick = pit_ticks_read();
}

int desktop_is_running(void)
{
    return desktop_active != 0u;
}

int desktop_tef_is_active(void)
{
    return tef_app_running != 0u;
}

int desktop_tef_draw_rect(int32_t x, int32_t y, uint32_t width,
                          uint32_t height, uint8_t color)
{
    if (tef_app_running == 0u || active_window != tef_app_window ||
        x < 0 || y < 0 || width == 0u || height == 0u) {
        return 0;
    }
    struct desktop_window *window = &windows[(uint32_t)tef_app_window];
    uint32_t content_width = window->width - 6u;
    uint32_t content_height = window->height - 20u;
    if ((uint32_t)x >= content_width || (uint32_t)y >= content_height) {
        return 0;
    }
    if (width > content_width - (uint32_t)x) {
        width = content_width - (uint32_t)x;
    }
    if (height > content_height - (uint32_t)y) {
        height = content_height - (uint32_t)y;
    }
    video_fill_rect(window->x + 3 + x, window->y + 17 + y,
                    width, height, color);
    return 1;
}

int desktop_tef_draw_text(int32_t x, int32_t y, const char *text,
                          uint8_t color)
{
    if (tef_app_running == 0u || active_window != tef_app_window ||
        x < 0 || y < 0 || text == 0) {
        return 0;
    }
    struct desktop_window *window = &windows[(uint32_t)tef_app_window];
    uint32_t content_width = window->width - 6u;
    uint32_t content_height = window->height - 20u;
    if ((uint32_t)x >= content_width ||
        (uint32_t)y + 9u > content_height ||
        video_text_width(text) > content_width - (uint32_t)x) {
        return 0;
    }
    video_draw_text(window->x + 3 + x, window->y + 17 + y, text, color);
    return 1;
}

/* Mouse relativo a area de conteudo da janela do TEF (origem em +3,+17). */
int desktop_tef_mouse_local(int32_t *x, int32_t *y, uint32_t *buttons,
                            int32_t *click_x, int32_t *click_y,
                            uint32_t *clicked)
{
    if (tef_app_running == 0u || active_window != tef_app_window ||
        windows[(uint32_t)tef_app_window].minimized ||
        !windows[(uint32_t)tef_app_window].open) {
        return 0;
    }
    struct mouse_state mouse;
    uint32_t mouse_x;
    uint32_t mouse_y;
    read_pointer(&mouse, &mouse_x, &mouse_y);
    const struct desktop_window *window =
        &windows[(uint32_t)tef_app_window];
    int32_t origin_x = window->x + 3;
    int32_t origin_y = window->y + 17;
    *x = (int32_t)mouse_x - origin_x;
    *y = (int32_t)mouse_y - origin_y;
    *buttons = mouse.buttons;
    *clicked = 0u;
    *click_x = 0;
    *click_y = 0;
    uint32_t raw_x;
    uint32_t raw_y;
    if (mouse_take_left_click(&raw_x, &raw_y)) {
        /* Mesma escala usada para desenhar e testar o cursor. */
        uint32_t scaled_x = raw_x * desktop_app_mouse_sensitivity() / 2u;
        if (scaled_x >= VIDEO_WIDTH) {
            scaled_x = VIDEO_WIDTH - 1u;
        }
        if (raw_y >= VIDEO_HEIGHT) {
            raw_y = VIDEO_HEIGHT - 1u;
        }
        *click_x = (int32_t)scaled_x - origin_x;
        *click_y = (int32_t)raw_y - origin_y;
        *clicked = 1u;
    }
    return 1;
}

int desktop_tef_begin_frame(void)
{
    if (tef_app_running == 0u ||
        !windows[(uint32_t)tef_app_window].open) {
        return 0;
    }
    struct mouse_state mouse;
    uint32_t mouse_x;
    uint32_t mouse_y;
    read_pointer(&mouse, &mouse_x, &mouse_y);
    update_tef_pointer(mouse_x, mouse_y, mouse.buttons);
    if (!windows[(uint32_t)tef_app_window].open) {
        return 0;
    }
    draw_frame(mouse_x, mouse_y);
    struct desktop_window *window = &windows[(uint32_t)tef_app_window];
    if (active_window == tef_app_window && !window->minimized) {
        video_fill_rect(window->x + 3, window->y + 17,
                        window->width - 6u, window->height - 20u, 15u);
    }
    last_render_tick = pit_ticks_read();
    return 1;
}

int desktop_tef_present(void)
{
    if (tef_app_running == 0u ||
        !windows[(uint32_t)tef_app_window].open) {
        return 0;
    }
    struct mouse_state mouse;
    uint32_t mouse_x;
    uint32_t mouse_y;
    read_pointer(&mouse, &mouse_x, &mouse_y);
    update_tef_pointer(mouse_x, mouse_y, mouse.buttons);
    if (!windows[(uint32_t)tef_app_window].open) {
        return 0;
    }
    if (active_window == tef_app_window &&
        !windows[(uint32_t)tef_app_window].minimized) {
        draw_cursor(mouse_x, mouse_y);
    } else {
        draw_frame(mouse_x, mouse_y);
    }
    video_present();
    return 1;
}

int desktop_run_app(uint32_t app_index, uint32_t *exit_code)
{
    if (app_index >= WINDOW_COUNT || exit_code == 0) {
        return 0;
    }
    for (uint32_t index = 0; index < WINDOW_COUNT; ++index) {
        windows[index] = (struct desktop_window){0};
    }
    task_order_count = 0u;
    active_window = -1;
    menu_open = 0u;
    return_to_shell_requested = 0u;
    window_placement_sequence = 0u;
    dragging = DRAG_NONE;
    hovered_icon = -1;
    desktop_apps_initialize();
    if (!video_set_graphics_mode()) {
        console_write("Unable to set VGA graphics mode.\n");
        return 0;
    }
    desktop_active = 1u;
    shell_set_idle_hook(desktop_idle_refresh);
    open_window(app_index);

    uint8_t previous_buttons = 0u;
    uint32_t previous_mouse_x = VIDEO_WIDTH / 2u;
    last_render_tick = pit_ticks_read() - DESKTOP_RENDER_INTERVAL_TICKS;
    *exit_code = 0u;
    for (;;) {
        struct mouse_state mouse;
        uint32_t mouse_x;
        uint32_t mouse_y;
        read_pointer(&mouse, &mouse_x, &mouse_y);
        char key;
        while (keyboard_read_character(&key)) {
            if ((uint8_t)key == 0x1bu) {
                exit_to_shell();
                return 1;
            }
            if (active_window >= 0 &&
                windows[(uint32_t)active_window].open &&
                !windows[(uint32_t)active_window].minimized) {
                desktop_app_handle_key((uint32_t)active_window, key);
            } else if (key == '0') {
                return_to_shell_requested = 1u;
            }
        }
        if (return_to_shell_requested != 0u) {
            exit_to_shell();
            return 1;
        }
        if ((mouse.buttons & 1u) != 0u &&
            (previous_buttons & 1u) == 0u) {
            handle_click(mouse_x, mouse_y);
        }
        update_drag(mouse_x, mouse_y, mouse.buttons);
        if (return_to_shell_requested != 0u) {
            exit_to_shell();
            return 1;
        }
        int32_t mouse_delta_x = (int32_t)mouse_x - (int32_t)previous_mouse_x;
        if (active_window == 3) {
            desktop_app_handle_mouse(3u, mouse_delta_x);
        }
        if (active_window >= 0 &&
            windows[(uint32_t)active_window].open &&
            !windows[(uint32_t)active_window].minimized) {
            struct desktop_window *window =
                &windows[(uint32_t)active_window];
            desktop_app_handle_pointer(
                (uint32_t)active_window,
                (int32_t)mouse_x - window->x - 3,
                (int32_t)mouse_y - window->y - 17,
                mouse.buttons);
        }
        previous_mouse_x = mouse_x;
        previous_buttons = mouse.buttons;
        uint32_t ticks = pit_ticks_read();
        if ((uint32_t)(ticks - last_render_tick) >=
            DESKTOP_RENDER_INTERVAL_TICKS) {
            render_frame(mouse_x, mouse_y);
        }
        __asm__ volatile ("hlt");
    }
}

static int32_t tef_window_for_name(const uint8_t *name,
                                   uint16_t name_length)
{
    if (name_length == 5u &&
        name[0] == 'A' && name[1] == 'r' && name[2] == 'e' &&
        name[3] == 'n' && name[4] == 'a') {
        return 3;
    }
    if (name_length == 5u &&
        name[0] == 'S' && name[1] == 'n' && name[2] == 'a' &&
        name[3] == 'k' && name[4] == 'e') {
        return 5;
    }
    if (name_length == 6u &&
        name[0] == 'T' && name[1] == 'e' && name[2] == 't' &&
        name[3] == 'r' && name[4] == 'i' && name[5] == 's') {
        return 6;
    }
    if (name_length == 5u &&
        name[0] == 'P' && name[1] == 'a' && name[2] == 'i' &&
        name[3] == 'n' && name[4] == 't') {
        return 7;
    }
    return 5;
}

int desktop_run_tef(const uint8_t *binary, uint32_t binary_size,
                    uint32_t entry_offset, const uint8_t *name,
                    uint16_t name_length, uint32_t *exit_code)
{
    if (binary == 0 || exit_code == 0) {
        return 0;
    }
    int started_desktop = desktop_active == 0u;
    int32_t previous_window = active_window;
    if (started_desktop && !start_desktop()) {
        console_write("Unable to set graphics mode.\n");
        return 0;
    }

    tef_app_name_length = name_length < sizeof(tef_app_name)
                              ? name_length : sizeof(tef_app_name) - 1u;
    for (uint32_t index = 0u; index < tef_app_name_length; ++index) {
        tef_app_name[index] = (char)name[index];
    }
    tef_app_name[tef_app_name_length] = '\0';

    tef_app_window = tef_window_for_name(name, name_length);
    open_window((uint32_t)tef_app_window);
    tef_previous_buttons = 0u;
    mouse_clear_clicks();
    tef_app_running = 1u;
    (void)desktop_tef_begin_frame();
    int executed = user_mode_execute(binary, binary_size, entry_offset,
                                     exit_code);
    tef_app_running = 0u;
    tef_app_name_length = 0u;
    tef_app_name[0] = '\0';
    if (started_desktop) {
        exit_to_shell();
    } else {
        active_window = previous_window >= 0 &&
                                windows[(uint32_t)previous_window].open
                            ? previous_window : -1;
        desktop_refresh();
    }
    return executed;
}

int desktop_winvm_open(const char *title, uint32_t client_width,
                       uint32_t client_height)
{
    uint8_t started_desktop = desktop_active == 0u;
    int32_t previous_window = active_window;
    if (title == 0 || !start_desktop()) {
        return 0;
    }
    winvm_started_desktop = started_desktop;
    winvm_previous_window = started_desktop ? -1 : previous_window;
    uint32_t title_index = 0u;
    while (title[title_index] != '\0' &&
           title_index + 1u < sizeof(winvm_window_title)) {
        winvm_window_title[title_index] = title[title_index];
        ++title_index;
    }
    winvm_window_title[title_index] = '\0';
    winvm_draw_command_count = 0u;
    winvm_bitmap_valid = 0u;
    open_window(WINVM_WINDOW);
    struct desktop_window *window = &windows[WINVM_WINDOW];
    if (client_width < WINDOW_MIN_WIDTH - 6u) {
        client_width = WINDOW_MIN_WIDTH - 6u;
    }
    if (client_height < WINDOW_MIN_HEIGHT - 20u) {
        client_height = WINDOW_MIN_HEIGHT - 20u;
    }
    if (client_width > VIDEO_WIDTH - 6u) {
        client_width = VIDEO_WIDTH - 6u;
    }
    if (client_height > TASKBAR_Y - 15u - 20u) {
        client_height = TASKBAR_Y - 15u - 20u;
    }
    window->width = client_width + 6u;
    window->height = client_height + 20u;
    window->x = ((int32_t)VIDEO_WIDTH - (int32_t)window->width) / 2;
    window->y = 24 + ((TASKBAR_Y - 24 - (int32_t)window->height) / 2);
    mouse_clear_clicks();
    struct mouse_state mouse;
    uint32_t mouse_x;
    uint32_t mouse_y;
    read_pointer(&mouse, &mouse_x, &mouse_y);
    winvm_previous_mouse_x = mouse_x;
    winvm_previous_mouse_y = mouse_y;
    winvm_previous_mouse_buttons = mouse.buttons;
    desktop_refresh();
    return 1;
}

void desktop_winvm_close(void)
{
    if (windows[WINVM_WINDOW].open == 0u) {
        return;
    }
    windows[WINVM_WINDOW].open = 0u;
    windows[WINVM_WINDOW].minimized = 0u;
    remove_task(WINVM_WINDOW);
    winvm_draw_command_count = 0u;
    winvm_bitmap_valid = 0u;
    winvm_window_title[0] = '\0';
    active_window =
        winvm_previous_window >= 0 &&
                windows[(uint32_t)winvm_previous_window].open
            ? winvm_previous_window : -1;
    if (winvm_started_desktop != 0u) {
        exit_to_shell();
    } else {
        desktop_refresh();
    }
    winvm_previous_window = -1;
    winvm_started_desktop = 0u;
}

void desktop_winvm_fill_rect(int32_t x, int32_t y, uint32_t width,
                             uint32_t height, uint8_t color)
{
    if (windows[WINVM_WINDOW].open == 0u || width == 0u || height == 0u) {
        return;
    }
    uint32_t client_width = windows[WINVM_WINDOW].width - 6u;
    uint32_t client_height = windows[WINVM_WINDOW].height - 20u;
    if (x < 0) {
        uint32_t trim = (uint32_t)(-(int64_t)x);
        if (trim >= width) {
            return;
        }
        width -= trim;
        x = 0;
    }
    if (y < 0) {
        uint32_t trim = (uint32_t)(-(int64_t)y);
        if (trim >= height) {
            return;
        }
        height -= trim;
        y = 0;
    }
    if ((uint32_t)x >= client_width || (uint32_t)y >= client_height) {
        return;
    }
    if (width > client_width - (uint32_t)x) {
        width = client_width - (uint32_t)x;
    }
    if (height > client_height - (uint32_t)y) {
        height = client_height - (uint32_t)y;
    }
    if (x == 0 && y == 0 && width == client_width &&
        height == client_height) {
        winvm_draw_command_count = 0u;
        winvm_bitmap_valid = 0u;
    }
    if (winvm_draw_command_count == WINVM_DRAW_COMMAND_MAX) {
        winvm_draw_command_count = 0u;
    }
    winvm_draw_commands[winvm_draw_command_count++] =
        (struct winvm_draw_command){
            .x = x, .y = y, .width = width, .height = height,
            .color = color, .is_text = 0u,
        };
}

void desktop_winvm_blit_rgb32(int32_t x, int32_t y, uint32_t dest_width,
                              uint32_t dest_height, const uint8_t *pixels,
                              uint32_t source_width, uint32_t source_height,
                              uint32_t stride, int top_down)
{
    if (windows[WINVM_WINDOW].open == 0u || pixels == 0 ||
        source_width == 0u || source_height == 0u ||
        source_width > VIDEO_VBE_WIDTH || source_height > VIDEO_VBE_HEIGHT ||
        stride < source_width * 4u || dest_width == 0u ||
        dest_height == 0u || x < 0 || y < 0) {
        return;
    }
    uint32_t client_width = windows[WINVM_WINDOW].width - 6u;
    uint32_t client_height = windows[WINVM_WINDOW].height - 20u;
    if ((uint32_t)x >= client_width || (uint32_t)y >= client_height) {
        return;
    }
    if (dest_width > client_width - (uint32_t)x) {
        dest_width = client_width - (uint32_t)x;
    }
    if (dest_height > client_height - (uint32_t)y) {
        dest_height = client_height - (uint32_t)y;
    }
    uint32_t bitmap_width =
        source_width > VIDEO_WIDTH ? VIDEO_WIDTH : source_width;
    uint32_t bitmap_height =
        source_height > VIDEO_HEIGHT ? VIDEO_HEIGHT : source_height;
    for (uint32_t row = 0u; row < bitmap_height; ++row) {
        uint32_t scaled_row = row * source_height / bitmap_height;
        uint32_t source_row = top_down != 0
                                  ? scaled_row : source_height - 1u - scaled_row;
        const uint8_t *source = pixels + source_row * stride;
        for (uint32_t column = 0u; column < bitmap_width; ++column) {
            uint32_t source_column = column * source_width / bitmap_width;
            uint8_t blue = source[source_column * 4u];
            uint8_t green = source[source_column * 4u + 1u];
            uint8_t red = source[source_column * 4u + 2u];
            winvm_bitmap[row * bitmap_width + column] =
                video_palette_index_rgb(red, green, blue);
        }
    }
    winvm_bitmap_width = bitmap_width;
    winvm_bitmap_height = bitmap_height;
    winvm_bitmap_x = (uint32_t)x;
    winvm_bitmap_y = (uint32_t)y;
    winvm_bitmap_dest_width = dest_width;
    winvm_bitmap_dest_height = dest_height;
    winvm_bitmap_valid = 1u;
    winvm_draw_command_count = 0u;
}

void desktop_winvm_set_title(const char *title)
{
    if (windows[WINVM_WINDOW].open == 0u || title == 0) {
        return;
    }
    uint32_t index = 0u;
    while (title[index] != '\0' && index + 1u < sizeof(winvm_window_title)) {
        winvm_window_title[index] = title[index];
        ++index;
    }
    winvm_window_title[index] = '\0';
    desktop_refresh();
}

void desktop_winvm_draw_text(int32_t x, int32_t y, const char *text,
                             uint8_t color)
{
    if (windows[WINVM_WINDOW].open == 0u || text == 0 || x < 0 || y < 0) {
        return;
    }
    uint32_t client_width = windows[WINVM_WINDOW].width - 6u;
    uint32_t client_height = windows[WINVM_WINDOW].height - 20u;
    if ((uint32_t)x >= client_width || (uint32_t)y + 9u > client_height) {
        return;
    }
    if (winvm_draw_command_count == WINVM_DRAW_COMMAND_MAX) {
        winvm_draw_command_count = 0u;
    }
    struct winvm_draw_command *command =
        &winvm_draw_commands[winvm_draw_command_count++];
    *command = (struct winvm_draw_command){
        .x = x, .y = y, .color = color, .is_text = 1u,
    };
    uint32_t index = 0u;
    while (text[index] != '\0' && index + 1u < sizeof(command->text) &&
           video_text_width(command->text) < client_width - (uint32_t)x) {
        command->text[index] = text[index];
        command->text[index + 1u] = '\0';
        ++index;
    }
}

int desktop_winvm_poll(uint32_t *message, uint32_t *wparam,
                       int32_t *x, int32_t *y)
{
    if (message == 0 || wparam == 0 || x == 0 || y == 0 ||
        windows[WINVM_WINDOW].open == 0u) {
        return 0;
    }
    struct keyboard_key_event key_event;
    if (keyboard_read_key_event(&key_event)) {
        *message = key_event.pressed != 0u ? 0x0100u : 0x0101u;
        *wparam = key_event.virtual_key;
        *x = 0;
        *y = 0;
        return 1;
    }
    struct mouse_state mouse;
    uint32_t mouse_x;
    uint32_t mouse_y;
    read_pointer(&mouse, &mouse_x, &mouse_y);
    struct desktop_window *window = &windows[WINVM_WINDOW];
    int32_t local_x = (int32_t)mouse_x - window->x - 3;
    int32_t local_y = (int32_t)mouse_y - window->y - 17;
    uint8_t pressed =
        (uint8_t)((mouse.buttons & 1u) != 0u &&
                  (winvm_previous_mouse_buttons & 1u) == 0u);
    uint8_t released =
        (uint8_t)((mouse.buttons & 1u) == 0u &&
                  (winvm_previous_mouse_buttons & 1u) != 0u);
    uint8_t moved = (uint8_t)(mouse_x != winvm_previous_mouse_x ||
                              mouse_y != winvm_previous_mouse_y);
    winvm_previous_mouse_x = mouse_x;
    winvm_previous_mouse_y = mouse_y;
    winvm_previous_mouse_buttons = mouse.buttons;
    if (pressed != 0u && mouse_y >= (uint32_t)window->y &&
        mouse_y < (uint32_t)(window->y + 15) &&
        mouse_x >= (uint32_t)(window->x + (int32_t)window->width - 14)) {
        *message = 0x0010u; /* WM_CLOSE */
        *wparam = 0u;
        *x = local_x;
        *y = local_y;
        return 1;
    }
    if ((pressed != 0u || released != 0u || moved != 0u) &&
        local_x >= 0 && local_y >= 0 &&
        (uint32_t)local_x < window->width - 6u &&
        (uint32_t)local_y < window->height - 20u) {
        *message = pressed != 0u ? 0x0201u
                   : released != 0u ? 0x0202u : 0x0200u;
        *wparam = (mouse.buttons & 1u) != 0u ? 1u : 0u;
        *x = local_x;
        *y = local_y;
        return 1;
    }
    return 0;
}

void desktop_winvm_present(void)
{
    desktop_refresh();
}

/* Redesenho forcado: o Terminal usa antes de comandos demorados. */
void desktop_refresh(void)
{
    if (desktop_active == 0u) {
        return;
    }
    struct mouse_state mouse;
    uint32_t mouse_x;
    uint32_t mouse_y;
    read_pointer(&mouse, &mouse_x, &mouse_y);
    render_frame(mouse_x, mouse_y);
}

/* Gancho do shell (ver shell_set_idle_hook): mantem a tela viva enquanto
 * um comando do Terminal espera por hardware ou pelo teclado. */
static void desktop_idle_refresh(void)
{
    if (desktop_active != 0u &&
        (uint32_t)(pit_ticks_read() - last_render_tick) >=
            DESKTOP_RENDER_INTERVAL_TICKS) {
        desktop_refresh();
    }
}

void desktop_run(void)
{
    for (uint32_t index = 0; index < WINDOW_COUNT; ++index) {
        windows[index] = (struct desktop_window){0};
    }
    task_order_count = 0u;
    active_window = -1;
    menu_open = 0u;
    return_to_shell_requested = 0u;
    window_placement_sequence = 0u;
    dragging = DRAG_NONE;
    hovered_icon = -1;
    desktop_apps_initialize();
    if (!video_set_graphics_mode()) {
        console_write("Unable to set VGA graphics mode.\n");
        return;
    }
    desktop_active = 1u;
    shell_set_idle_hook(desktop_idle_refresh);

    uint8_t previous_buttons = 0u;
    uint32_t previous_mouse_x = VIDEO_WIDTH / 2u;
    last_render_tick = pit_ticks_read() - DESKTOP_RENDER_INTERVAL_TICKS;
    for (;;) {
        struct mouse_state mouse;
        uint32_t mouse_x;
        uint32_t mouse_y;
        read_pointer(&mouse, &mouse_x, &mouse_y);
        char key;
        while (keyboard_read_character(&key)) {
            if ((uint8_t)key == 0x1bu) {
                exit_to_shell();
                return;
            }
            if (active_window >= 0 &&
                windows[(uint32_t)active_window].open &&
                !windows[(uint32_t)active_window].minimized) {
                desktop_app_handle_key((uint32_t)active_window, key);
            } else if (key >= '1' && key <= '9') {
                open_window((uint32_t)(key - '1'));
            } else if (key == '0') {
                return_to_shell_requested = 1u;
            }
        }
        if (terminal_take_close_request()) {
            windows[TERMINAL_WINDOW].open = 0u;
            remove_task(TERMINAL_WINDOW);
            if (active_window == (int32_t)TERMINAL_WINDOW) {
                active_window = -1;
            }
        }
        if (return_to_shell_requested != 0u) {
            exit_to_shell();
            return;
        }

        if ((mouse.buttons & 1u) != 0u &&
            (previous_buttons & 1u) == 0u) {
            handle_click(mouse_x, mouse_y);
        }
        update_drag(mouse_x, mouse_y, mouse.buttons);
        if (return_to_shell_requested != 0u) {
            exit_to_shell();
            return;
        }
        int32_t mouse_delta_x = (int32_t)mouse_x - (int32_t)previous_mouse_x;
        if (active_window == 3) {
            desktop_app_handle_mouse(3u, mouse_delta_x);
        }
        if (active_window >= 0 &&
            windows[(uint32_t)active_window].open &&
            !windows[(uint32_t)active_window].minimized) {
            struct desktop_window *window =
                &windows[(uint32_t)active_window];
            desktop_app_handle_pointer(
                (uint32_t)active_window,
                (int32_t)mouse_x - window->x - 3,
                (int32_t)mouse_y - window->y - 17,
                mouse.buttons);
        }
        previous_mouse_x = mouse_x;
        previous_buttons = mouse.buttons;
        uint32_t ticks = pit_ticks_read();
        if ((uint32_t)(ticks - last_render_tick) >=
            DESKTOP_RENDER_INTERVAL_TICKS) {
            render_frame(mouse_x, mouse_y);
        }
        __asm__ volatile ("hlt");
    }
}