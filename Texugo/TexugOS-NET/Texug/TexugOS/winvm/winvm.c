/* Ponto de entrada do WinVM: prepara a memoria guest e executa o laco. */
#include "winvm_internal.h"

#define DEFAULT_MEMORY (8u * 1024u * 1024u)
#define MIN_MEMORY (1u * 1024u * 1024u)
#define CANCEL_POLL_MASK 0x3FFFu

const char *winvm_status_text(enum winvm_status status)
{
    switch (status) {
    case WINVM_EXITED: return "programa terminou";
    case WINVM_ERR_FORMAT: return "executavel invalido ou nao suportado";
    case WINVM_ERR_NOMEM: return "memoria insuficiente para a VM";
    case WINVM_ERR_MEMORY: return "acesso invalido a memoria";
    case WINVM_ERR_OPCODE: return "instrucao nao suportada";
    case WINVM_ERR_API: return "funcao do Windows nao implementada";
    case WINVM_ERR_DIVIDE: return "erro de divisao";
    case WINVM_ERR_LIMIT: return "limite de instrucoes excedido";
    case WINVM_ERR_CANCELLED: return "execucao cancelada";
    }
    return "erro desconhecido";
}

static void finish(struct wvm *vm, struct winvm_result *res)
{
    uint32_t i;

    res->status = vm->pending_status >= 0 ? (enum winvm_status)vm->pending_status
                                          : WINVM_EXITED;
    res->exit_code = vm->exit_code;
    res->fault_address = vm->fault_address;
    res->fault_eip = vm->insn_eip;
    res->image_base = vm->image_base;
    res->entry_point = vm->entry;
    res->subsystem = vm->subsystem;
    res->instructions = vm->insn_count;
    for (i = 0; i < 4; i++) {
        res->fault_opcode[i] = 0;
        if (wvm_range_ok(vm, vm->insn_eip + i, 1)) {
            res->fault_opcode[i] = vm->mem[vm->insn_eip + i];
        }
    }
    for (i = 0; vm->message[i] && i + 1 < sizeof(res->message); i++) {
        res->message[i] = vm->message[i];
    }
    res->message[i] = 0;
}

int winvm_run(const uint8_t *file, uint32_t file_size, const char *cmdline,
              const struct winvm_host *host, struct winvm_result *res)
{
    struct wvm *vm;
    uint32_t want, size, limit, i, stack_top;
    uint8_t *mem = 0;

    wvm_fill(res, 0, sizeof(*res));
    if (!host || !host->alloc || !host->release) {
        res->status = WINVM_ERR_NOMEM;
        return -1;
    }
    vm = host->alloc(host->context, sizeof(*vm));
    if (!vm) {
        res->status = WINVM_ERR_NOMEM;
        return -1;
    }
    wvm_fill(vm, 0, sizeof(*vm));

    want = host->memory_bytes ? host->memory_bytes : DEFAULT_MEMORY;
    for (size = want; size >= MIN_MEMORY; size >>= 1) {
        mem = host->alloc(host->context, size);
        if (mem || host->memory_bytes) {
            break;
        }
    }
    if (!mem) {
        host->release(host->context, vm);
        res->status = WINVM_ERR_NOMEM;
        return -1;
    }
    wvm_fill(mem, 0, size);

    vm->host = host;
    vm->mem = mem;
    vm->mem_size = size;
    vm->pending_status = -1;
    vm->rand_state = 1;

    if (wvm_pe_load(vm, file, file_size) == 0) {
        /* linha de comando */
        const char *c = cmdline ? cmdline : "program.exe";
        uint32_t n = wvm_strlen(c);

        if (n > WVM_PAGE - 2) {
            n = WVM_PAGE - 2;
        }
        wvm_copy(mem + vm->cmdline_addr, c, n);
        mem[vm->cmdline_addr + n] = 0;

        stack_top = vm->heap_base - 16u;
        wvm_cpu_reset(vm, vm->entry, stack_top);
        /* Thunk zero encerra o entrypoint; callbacks usam sentinela separada. */
        vm->r[ESP] -= 4;
        wvm_wr32(vm, vm->r[ESP], vm->thunk_base);
        vm->running = 1;

        limit = host->instruction_limit ? host->instruction_limit : 0x7FFFFFFFu;
        while (vm->running && vm->pending_status < 0) {
            uint32_t off = vm->eip - vm->thunk_base;

            if ((vm->gui_callback_active != 0u ||
                 vm->crt_init_active != 0u) &&
                vm->eip == vm->thunk_base + WVM_GUI_RETURN_OFFSET) {
                wvm_api_dispatch(vm, WVM_MAX_THUNKS);
            } else if (off < vm->thunk_count * WVM_THUNK_STRIDE) {
                wvm_api_dispatch(vm, off / WVM_THUNK_STRIDE);
            } else {
                wvm_cpu_step(vm);
            }
            if ((vm->insn_count & CANCEL_POLL_MASK) == 0 &&
                host->should_cancel &&
                host->should_cancel(host->context)) {
                wvm_fail(vm, WINVM_ERR_CANCELLED, 0, "cancelado pelo usuario");
            }
            if (vm->gui_window_open == 0u && vm->insn_count > limit) {
                wvm_fail(vm, WINVM_ERR_LIMIT, vm->eip,
                         "limite de instrucoes excedido");
            }
        }
    }

    finish(vm, res);
    i = (uint32_t)res->status;
    host->release(host->context, mem);
    host->release(host->context, vm);
    return i == WINVM_EXITED ? 0 : -1;
}