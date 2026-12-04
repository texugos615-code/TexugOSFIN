#ifndef TEXUGOS_KEYBOARD_H
#define TEXUGOS_KEYBOARD_H

#include <stdint.h>

struct keyboard_key_event {
    uint16_t virtual_key;
    uint8_t pressed;
};

void keyboard_initialize(void);
void keyboard_handle_interrupt(void);
int keyboard_read_character(char *character);
int keyboard_read_key_event(struct keyboard_key_event *event);
int keyboard_take_enter_pressed(void);
void keyboard_clear_enter_pressed(void);
void keyboard_discard_pending_input(void);

#endif
