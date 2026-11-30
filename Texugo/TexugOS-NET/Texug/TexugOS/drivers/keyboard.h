#ifndef TEXUGOS_KEYBOARD_H
#define TEXUGOS_KEYBOARD_H

void keyboard_initialize(void);
void keyboard_handle_interrupt(void);
int keyboard_read_character(char *character);
int keyboard_take_enter_pressed(void);
void keyboard_clear_enter_pressed(void);
void keyboard_discard_pending_input(void);

#endif
