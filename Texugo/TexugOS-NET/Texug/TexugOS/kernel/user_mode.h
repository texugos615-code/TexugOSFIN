#ifndef TEXUGOS_USER_MODE_H
#define TEXUGOS_USER_MODE_H

#include <stdint.h>

int user_mode_self_test(void);
int user_mode_execute(const uint8_t *binary, uint32_t binary_size,
                      uint32_t entry_offset, uint32_t *exit_code);
void user_mode_cancel(void);
int user_mode_was_cancelled(void);
int user_mode_should_cancel_on_enter(void);
uint32_t user_mode_handle_syscall(uint32_t number, uint32_t argument1,
                                  uint32_t argument2, uint32_t argument3,
                                  uint32_t argument4, uint32_t argument5);
void user_mode_abort(uint32_t vector, uint32_t error_code, uint32_t eip)
    __attribute__((noreturn));
void user_mode_diagnostic(char *buffer, uint32_t size);
uint32_t user_mode_diagnostic_vector(void);
uint32_t user_mode_diagnostic_address(void);
uint32_t user_mode_diagnostic_error(void);
uint32_t user_mode_diagnostic_eip(void);

#endif
