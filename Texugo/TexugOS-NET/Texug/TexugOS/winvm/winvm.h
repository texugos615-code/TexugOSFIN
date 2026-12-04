#ifndef TEXUGOS_WINVM_H
#define TEXUGOS_WINVM_H

/*
 * WinVM - maquina virtual para executaveis Windows (PE32 / .exe) do TexugOS.
 *
 * Interpreta codigo x86 de 32 bits (subconjunto inteiro) dentro de uma
 * memoria "guest" isolada (um unico bloco alocado pelo host) e traduz as
 * chamadas de API do Windows (kernel32, user32, msvcrt) para funcoes do
 * proprio TexugOS por meio da estrutura winvm_host. O guest nunca enxerga
 * memoria do kernel: todo acesso e verificado contra os limites do bloco.
 *
 * Este modulo e freestanding (sem libc): compila no kernel (-m32
 * -ffreestanding) e no host (testes) sem alteracoes.
 */

#include <stdint.h>

enum winvm_status {
    WINVM_EXITED = 0,        /* programa terminou (ExitProcess ou retorno) */
    WINVM_ERR_FORMAT,        /* nao e um PE32 x86 valido/suportado */
    WINVM_ERR_NOMEM,         /* nao foi possivel alocar a memoria guest */
    WINVM_ERR_MEMORY,        /* acesso invalido a memoria guest */
    WINVM_ERR_OPCODE,        /* instrucao x86 nao suportada */
    WINVM_ERR_API,           /* funcao Win32 importada nao implementada */
    WINVM_ERR_DIVIDE,        /* divisao por zero / estouro */
    WINVM_ERR_LIMIT,         /* limite de instrucoes excedido */
    WINVM_ERR_CANCELLED      /* cancelado pelo usuario */
};

struct winvm_gui_event {
    uint32_t message;
    uint32_t wparam;
    int32_t x;
    int32_t y;
};

struct winvm_host {
    void *context;
    /* Memoria do guest: alocada uma vez por execucao (kmalloc/malloc). */
    void *(*alloc)(void *context, uint32_t size);
    void (*release)(void *context, void *pointer);
    /* Console: saida e entrada (getc devolve -1 se nao ha tecla). */
    void (*putc)(void *context, char character);
    int (*getc)(void *context);
    /* Relogio em milissegundos (GetTickCount, Sleep). */
    uint32_t (*milliseconds)(void *context);
    /* Chamado periodicamente; retornar != 0 cancela a execucao. */
    int (*should_cancel)(void *context);
    /* GUI simplificada: desenho no client area da janela TexugOS ativa. */
    int (*gui_open)(void *context, const char *title, uint32_t width,
                    uint32_t height);
    void (*gui_close)(void *context);
    void (*gui_fill_rect)(void *context, int32_t x, int32_t y,
                          uint32_t width, uint32_t height, uint8_t color);
    void (*gui_draw_text)(void *context, int32_t x, int32_t y,
                          const char *text, uint8_t color);
    void (*gui_blit_rgb32)(void *context, int32_t x, int32_t y,
                           uint32_t dest_width, uint32_t dest_height,
                           const uint8_t *pixels, uint32_t source_width,
                           uint32_t source_height, uint32_t stride,
                           int top_down);
    void (*gui_set_title)(void *context, const char *title);
    void (*gui_present)(void *context);
    int (*gui_poll)(void *context, struct winvm_gui_event *event);
    void (*gui_wait)(void *context);
    int (*file_size)(void *context, const char *name, uint32_t *size);
    int (*file_read)(void *context, const char *name, void *buffer,
                     uint32_t capacity, uint32_t *size);
    /* Directory creation returns 0 or a CRT errno value. */
    int (*directory_create)(void *context, const char *path);
    /* Bytes de memoria guest desejados (0 = padrao de 8 MiB). */
    uint32_t memory_bytes;
    /* Maximo de instrucoes de console (0 = padrao de 2^31).
     * Aplicacoes graficas nao tem esse limite apos abrir a janela. */
    uint32_t instruction_limit;
};

struct winvm_result {
    enum winvm_status status;
    uint32_t exit_code;      /* codigo de saida quando status == EXITED */
    uint32_t fault_eip;      /* EIP da instrucao que falhou */
    uint32_t fault_address;  /* endereco guest invalido, quando aplicavel */
    uint8_t fault_opcode[4]; /* primeiros bytes da instrucao que falhou */
    char message[96];        /* descricao curta (ex.: "kernel32!CreateFileW") */
    uint32_t image_base;
    uint32_t entry_point;
    uint8_t subsystem;       /* 2 = GUI, 3 = console */
    uint64_t instructions;   /* instrucoes executadas */
};

/* Executa um .exe ja carregado em memoria. cmdline pode ser 0. */
int winvm_run(const uint8_t *file, uint32_t file_size, const char *cmdline,
              const struct winvm_host *host, struct winvm_result *result);

/* Texto curto em portugues para um status. */
const char *winvm_status_text(enum winvm_status status);

/* Verificacao rapida de assinatura MZ/PE (para o shell decidir como abrir). */
int winvm_is_pe32(const uint8_t *file, uint32_t file_size);

#endif