#ifndef TEXUGOS_WINVM_INTERNAL_H
#define TEXUGOS_WINVM_INTERNAL_H

#include "winvm.h"

#define WVM_PAGE 0x1000u
#define WVM_NULL_GUARD 0x1000u   /* [0, 0x1000) sempre invalido */
#define WVM_MAX_THUNKS 512u
#define WVM_THUNK_STRIDE 8u
#define WVM_GUI_RETURN_OFFSET WVM_PAGE
#define WVM_MAX_GUI_CLASSES 8u
#define WVM_GUI_QUEUE_SIZE 16u
#define WVM_MAX_OPEN_FILES 8u

enum { EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI };

#define FL_CF 0x0001u
#define FL_PF 0x0004u
#define FL_AF 0x0010u
#define FL_ZF 0x0040u
#define FL_SF 0x0080u
#define FL_DF 0x0400u
#define FL_OF 0x0800u
#define FL_ARITH (FL_CF | FL_PF | FL_AF | FL_ZF | FL_SF | FL_OF)

struct wvm;
typedef uint32_t (*wvm_api_fn)(struct wvm *vm);

struct wvm_api {
    const char *name;        /* nome da funcao (sem DLL) */
    uint8_t arg_words;       /* palavras de argumento na pilha */
    uint8_t cdecl_call;      /* 1 = chamador limpa a pilha */
    wvm_api_fn function;
};

struct wvm_thunk {
    const struct wvm_api *api;   /* 0 = nao implementada */
    char name[48];               /* "dll!funcao", para mensagens */
};

struct wvm_gui_class {
    char name[32];
    uint32_t window_proc;
};

struct wvm_gui_message {
    uint32_t hwnd;
    uint32_t message;
    uint32_t wparam;
    uint32_t lparam;
    int32_t x;
    int32_t y;
};

struct wvm_file {
    uint32_t buffer;
    uint32_t size;
    uint32_t position;
    uint8_t open;
};

struct wvm {
    const struct winvm_host *host;
    uint8_t *mem;
    uint32_t mem_size;

    uint32_t r[8];
    uint32_t eip;
    uint32_t eflags;
    uint32_t fs_base;

    /* imagem PE */
    uint32_t image_base;
    uint32_t image_size;
    uint32_t entry;
    uint8_t subsystem;

    /* thunks de API: cada import aponta para thunk_base + i*STRIDE */
    uint32_t thunk_base;
    uint32_t thunk_count;
    struct wvm_thunk thunks[WVM_MAX_THUNKS];

    /* heap guest */
    uint32_t heap_base;
    uint32_t heap_end;
    uint32_t heap_brk;
    uint32_t cmdline_addr;
    uint32_t last_error;
    uint32_t rand_state;

    /* Subconjunto User32/GDI da janela grafica. */
    struct wvm_gui_class gui_classes[WVM_MAX_GUI_CLASSES];
    struct wvm_gui_message gui_queue[WVM_GUI_QUEUE_SIZE];
    uint32_t gui_class_count;
    uint32_t gui_queue_head;
    uint32_t gui_queue_count;
    uint32_t gui_window_proc;
    uint32_t gui_hwnd;
    uint32_t gui_width;
    uint32_t gui_height;
    uint32_t gui_text_color;
    uint32_t gui_bg_color;
    uint32_t gui_callback_esp;
    uint32_t gui_callback_return;
    uint8_t gui_callback_active;
    uint8_t gui_api_transfer;
    uint8_t gui_window_open;
    uint8_t gui_window_visible;
    uint8_t gui_mouse_down;
    uint8_t gui_brush_count;
    uint8_t gui_brush_colors[16];
    uint32_t crt_init_next;
    uint32_t crt_init_end;
    uint32_t crt_init_stack;
    uint32_t crt_init_return;
    uint32_t crt_fmode_addr;
    uint32_t crt_commode_addr;
    uint32_t crt_errno_addr;
    uint8_t crt_init_active;
    struct wvm_file files[WVM_MAX_OPEN_FILES];

    /* estado de execucao */
    int running;
    int pending_status;      /* enum winvm_status, ou -1 */
    uint32_t exit_code;
    uint32_t fault_address;
    uint32_t insn_eip;
    uint64_t insn_count;
    char message[96];
};

/* acesso a memoria guest (marcam falha em vm->pending_status) */
uint8_t wvm_rd8(struct wvm *vm, uint32_t address);
uint16_t wvm_rd16(struct wvm *vm, uint32_t address);
uint32_t wvm_rd32(struct wvm *vm, uint32_t address);
void wvm_wr8(struct wvm *vm, uint32_t address, uint8_t value);
void wvm_wr16(struct wvm *vm, uint32_t address, uint16_t value);
void wvm_wr32(struct wvm *vm, uint32_t address, uint32_t value);
int wvm_range_ok(const struct wvm *vm, uint32_t address, uint32_t length);
void wvm_fail(struct wvm *vm, enum winvm_status status, uint32_t address,
              const char *message);
/* copia string guest (terminada em 0) para buffer host; devolve tamanho */
uint32_t wvm_read_cstring(struct wvm *vm, uint32_t address, char *out,
                          uint32_t capacity);

/* cpu */
void wvm_cpu_reset(struct wvm *vm, uint32_t entry, uint32_t stack_top);
void wvm_cpu_step(struct wvm *vm);

/* pe */
int wvm_pe_load(struct wvm *vm, const uint8_t *file, uint32_t size);

/* api */
const struct wvm_api *wvm_api_find(const char *name);
void wvm_api_dispatch(struct wvm *vm, uint32_t thunk_index);
uint32_t wvm_arg(struct wvm *vm, uint32_t index);
void wvm_heap_init(struct wvm *vm, uint32_t base, uint32_t end);
uint32_t wvm_heap_alloc(struct wvm *vm, uint32_t size, int zero);
void wvm_heap_free(struct wvm *vm, uint32_t address);

/* utilitarios freestanding */
/* divisao sem sinal de 64 bits (o kernel nao linka libgcc); d != 0 */
uint64_t wvm_udiv64(uint64_t n, uint64_t d, uint64_t *remainder);
void wvm_copy(void *dst, const void *src, uint32_t n);
void wvm_fill(void *dst, uint8_t value, uint32_t n);
int wvm_streq_nocase(const char *a, const char *b);
uint32_t wvm_strlen(const char *s);

#endif