#ifndef TEXUGOS_DESKTOP_H
#define TEXUGOS_DESKTOP_H

#include <stdint.h>

void desktop_run(void);
int desktop_run_app(uint32_t app_index, uint32_t *exit_code);
int desktop_run_tef(const uint8_t *binary, uint32_t binary_size,
                    uint32_t entry_offset, const uint8_t *name,
                    uint16_t name_length, uint32_t *exit_code);

/* 1 enquanto desktop_run() esta em execucao. */
int desktop_is_running(void);

/* Redesenha o desktop agora (usado pelo Terminal durante comandos). */
void desktop_refresh(void);
int desktop_tef_is_active(void);
int desktop_tef_draw_rect(int32_t x, int32_t y, uint32_t width,
                          uint32_t height, uint8_t color);
int desktop_tef_draw_text(int32_t x, int32_t y, const char *text,
                          uint8_t color);
int desktop_tef_begin_frame(void);
int desktop_tef_mouse_local(int32_t *x, int32_t *y, uint32_t *buttons,
                            int32_t *click_x, int32_t *click_y,
                            uint32_t *clicked);
int desktop_tef_present(void);
int desktop_winvm_open(const char *title, uint32_t client_width,
                       uint32_t client_height);
void desktop_winvm_close(void);
void desktop_winvm_fill_rect(int32_t x, int32_t y, uint32_t width,
                             uint32_t height, uint8_t color);
void desktop_winvm_draw_text(int32_t x, int32_t y, const char *text,
                             uint8_t color);
void desktop_winvm_blit_rgb32(int32_t x, int32_t y, uint32_t dest_width,
                              uint32_t dest_height, const uint8_t *pixels,
                              uint32_t source_width, uint32_t source_height,
                              uint32_t stride, int top_down);
void desktop_winvm_set_title(const char *title);
int desktop_winvm_poll(uint32_t *message, uint32_t *wparam,
                       int32_t *x, int32_t *y);
void desktop_winvm_present(void);

#endif