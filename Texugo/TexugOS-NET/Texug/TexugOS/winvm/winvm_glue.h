#ifndef TEXUGOS_WINVM_GLUE_H
#define TEXUGOS_WINVM_GLUE_H

#include <stdint.h>

/* Se `name` termina em .EXE, executa o programa na WinVM e devolve 1
 * (tratado, mesmo que a execucao falhe; o diagnostico vai ao console).
 * Devolve 0 se o nome nao e de um .EXE: o chamador segue com o fluxo
 * normal (TEF). `cmdline` pode ser 0. */
int winvm_shell_try_run(uint32_t directory, const char *name,
                        const char *cmdline);

/* Executa explicitamente um .EXE; devolve o codigo de saida do programa,
 * ou -1 se nao foi possivel executa-lo. */
int winvm_run_file(uint32_t directory, const char *name, const char *cmdline);

#endif