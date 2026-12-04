/*
 * Camada de API Win32 do WinVM (HLE): traduz kernel32/user32/msvcrt para o
 * host. Cada funcao le seus argumentos da pilha guest com wvm_arg().
 */
#include "winvm_internal.h"

#define H_STDIN 0x0Au
#define H_STDOUT 0x0Bu
#define H_STDERR 0x0Cu
#define H_PROCESS_HEAP 0x100u

/* ---------------------------------------------------------------- util */

uint32_t wvm_arg(struct wvm *vm, uint32_t index)
{
    return wvm_rd32(vm, vm->r[ESP] + 4u + index * 4u);
}

void wvm_copy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = dst;
    const uint8_t *s = src;

    while (n--) {
        *d++ = *s++;
    }
}

void wvm_fill(void *dst, uint8_t value, uint32_t n)
{
    uint8_t *d = dst;

    while (n--) {
        *d++ = value;
    }
}

uint64_t wvm_udiv64(uint64_t n, uint64_t d, uint64_t *remainder)
{
    uint64_t q = 0, r = 0;
    int i;

    for (i = 63; i >= 0; i--) {
        r = (r << 1) | ((n >> i) & 1u);
        if (r >= d) {
            r -= d;
            q |= (uint64_t)1 << i;
        }
    }
    *remainder = r;
    return q;
}

uint32_t wvm_strlen(const char *s)
{
    uint32_t n = 0;

    while (s[n]) {
        n++;
    }
    return n;
}

int wvm_streq_nocase(const char *a, const char *b)
{
    for (;; a++, b++) {
        char x = *a, y = *b;

        if (x >= 'A' && x <= 'Z') {
            x = (char)(x + 32);
        }
        if (y >= 'A' && y <= 'Z') {
            y = (char)(y + 32);
        }
        if (x != y) {
            return 0;
        }
        if (!x) {
            return 1;
        }
    }
}

/* ponteiro host para regiao guest validada (ou 0 e marca falha) */
static uint8_t *gp(struct wvm *vm, uint32_t address, uint32_t length)
{
    if (!wvm_range_ok(vm, address, length)) {
        wvm_fail(vm, WINVM_ERR_MEMORY, address, "acesso a memoria invalida");
        return 0;
    }
    return vm->mem + address;
}

static uint32_t guest_strlen(struct wvm *vm, uint32_t address)
{
    uint32_t n = 0;

    while (n < 0x100000u && wvm_rd8(vm, address + n) != 0 &&
           vm->pending_status < 0) {
        n++;
    }
    return n;
}

static void out_char(struct wvm *vm, char c)
{
    if (vm->host->putc) {
        vm->host->putc(vm->host->context, c);
    }
}

static void out_bytes(struct wvm *vm, uint32_t address, uint32_t length)
{
    uint8_t *p = gp(vm, address, length);
    uint32_t i;

    for (i = 0; p && i < length; i++) {
        out_char(vm, (char)p[i]);
    }
}

static void out_text(struct wvm *vm, const char *s)
{
    while (*s) {
        out_char(vm, *s++);
    }
}

static uint32_t ticks_ms(struct wvm *vm)
{
    return vm->host->milliseconds ? vm->host->milliseconds(vm->host->context)
                                  : 0;
}

static int cancelled(struct wvm *vm)
{
    if (vm->host->should_cancel && vm->host->should_cancel(vm->host->context)) {
        wvm_fail(vm, WINVM_ERR_CANCELLED, 0, "cancelado pelo usuario");
        return 1;
    }
    return 0;
}

/* le uma tecla (bloqueante); -1 = fim da entrada/cancelado */
static int wait_char(struct wvm *vm)
{
    for (;;) {
        int c;

        if (!vm->host->getc) {
            return -1;
        }
        c = vm->host->getc(vm->host->context);
        if (c >= 0) {
            return c;
        }
        if (c == -2 || cancelled(vm)) {
            return -1;
        }
    }
}

/* ---------------------------------------------------------------- heap guest */

#define HEAP_HDR 16u
#define HEAP_USED 0x48454150u /* "HEAP" */
#define HEAP_FREE 0x46524545u /* "FREE" */

static uint32_t round16(uint32_t n)
{
    return (n + 15u) & ~15u;
}

void wvm_heap_init(struct wvm *vm, uint32_t base, uint32_t end)
{
    vm->heap_base = (base + 15u) & ~15u;
    vm->heap_end = end;
    vm->heap_brk = vm->heap_base;
}

uint32_t wvm_heap_alloc(struct wvm *vm, uint32_t size, int zero)
{
    uint32_t p, need, found = 0;

    if (size == 0) {
        size = 1;
    }
    if (size > vm->heap_end - vm->heap_base) {
        return 0;
    }
    need = round16(size);
    for (p = vm->heap_base; p < vm->heap_brk;) {
        uint32_t bsize = wvm_rd32(vm, p), magic = wvm_rd32(vm, p + 4);

        if (vm->pending_status >= 0 || bsize == 0) {
            return 0;
        }
        if (magic == HEAP_FREE && bsize >= need) {
            if (bsize >= need + HEAP_HDR + 16u) { /* divide o bloco */
                wvm_wr32(vm, p + HEAP_HDR + need, bsize - need - HEAP_HDR);
                wvm_wr32(vm, p + HEAP_HDR + need + 4, HEAP_FREE);
                wvm_wr32(vm, p, need);
            }
            found = p;
            break;
        }
        p += HEAP_HDR + bsize;
    }
    if (!found) {
        if (vm->heap_end - vm->heap_brk < HEAP_HDR + need) {
            return 0;
        }
        found = vm->heap_brk;
        wvm_wr32(vm, found, need);
        vm->heap_brk += HEAP_HDR + need;
    }
    wvm_wr32(vm, found + 4, HEAP_USED);
    if (zero) {
        wvm_fill(vm->mem + found + HEAP_HDR, 0, wvm_rd32(vm, found));
    }
    return found + HEAP_HDR;
}

static int heap_valid(struct wvm *vm, uint32_t address)
{
    return address >= vm->heap_base + HEAP_HDR && address < vm->heap_brk &&
           (address & 15u) == 0 &&
           wvm_rd32(vm, address - 12) == HEAP_USED;
}

void wvm_heap_free(struct wvm *vm, uint32_t address)
{
    uint32_t p, next;

    if (!heap_valid(vm, address)) {
        return;
    }
    p = address - HEAP_HDR;
    wvm_wr32(vm, p + 4, HEAP_FREE);
    /* funde com os blocos livres seguintes */
    for (;;) {
        next = p + HEAP_HDR + wvm_rd32(vm, p);
        if (next >= vm->heap_brk || wvm_rd32(vm, next + 4) != HEAP_FREE) {
            break;
        }
        wvm_wr32(vm, p, wvm_rd32(vm, p) + HEAP_HDR + wvm_rd32(vm, next));
    }
    if (p + HEAP_HDR + wvm_rd32(vm, p) >= vm->heap_brk) {
        vm->heap_brk = p; /* ultimo bloco: devolve ao topo */
    }
}

static uint32_t heap_size_of(struct wvm *vm, uint32_t address)
{
    return heap_valid(vm, address) ? wvm_rd32(vm, address - HEAP_HDR) : 0;
}

static uint32_t heap_realloc(struct wvm *vm, uint32_t address, uint32_t size,
                             int zero)
{
    uint32_t old, fresh;

    if (address == 0) {
        return wvm_heap_alloc(vm, size, zero);
    }
    old = heap_size_of(vm, address);
    if (old == 0) {
        return 0;
    }
    if (round16(size ? size : 1) <= old) {
        return address;
    }
    fresh = wvm_heap_alloc(vm, size, zero);
    if (fresh) {
        wvm_copy(vm->mem + fresh, vm->mem + address, old);
        wvm_heap_free(vm, address);
    }
    return fresh;
}

/* ---------------------------------------------------------------- printf */

struct sink {
    struct wvm *vm;
    uint32_t dst;   /* 0 = console */
    uint32_t count;
    uint32_t write_limit;
    uint8_t bounded;
};

static void sink_put(struct sink *s, char c)
{
    if (s->dst && (!s->bounded || s->count < s->write_limit)) {
        wvm_wr8(s->vm, s->dst + s->count, (uint8_t)c);
    } else if (!s->dst && !s->bounded) {
        out_char(s->vm, c);
    }
    s->count++;
}

static void pad(struct sink *s, char c, int n)
{
    while (n-- > 0) {
        sink_put(s, c);
    }
}

static uint32_t format_arg(struct wvm *vm, uint32_t *cursor,
                           uint8_t indirect)
{
    uint32_t value;

    if (!indirect) {
        return wvm_arg(vm, (*cursor)++);
    }
    if (*cursor > 0xffffffffu - 4u) {
        wvm_fail(vm, WINVM_ERR_MEMORY, *cursor,
                 "invalid CRT va_list pointer");
        return 0u;
    }
    value = wvm_rd32(vm, *cursor);
    *cursor += 4u;
    return value;
}

/* Formata como printf; o cursor pode apontar para argumentos da pilha ou va_list. */
static uint32_t format(struct wvm *vm, uint32_t fmt, uint32_t cursor,
                       uint8_t indirect, struct sink *s)
{
    uint32_t i = 0;

    for (;;) {
        char c = (char)wvm_rd8(vm, fmt + i++);
        int left = 0, zero = 0, plus = 0, alt = 0, width = 0, prec = -1;
        int is64 = 0, upper = 0;
        uint64_t value;
        int negative = 0, base = 10, len = 0;
        char tmp[24];

        if (c == 0 || vm->pending_status >= 0) {
            break;
        }
        if (c != '%') {
            sink_put(s, c);
            continue;
        }
        for (;;) {
            c = (char)wvm_rd8(vm, fmt + i);
            if (c == '-') {
                left = 1;
            } else if (c == '0') {
                zero = 1;
            } else if (c == '+') {
                plus = 1;
            } else if (c == '#') {
                alt = 1;
            } else if (c != ' ') {
                break;
            }
            i++;
        }
        if (c == '*') {
            width = (int)format_arg(vm, &cursor, indirect);
            if (width < 0) {
                left = 1;
                width = -width;
            }
            i++;
        } else {
            while (c >= '0' && c <= '9') {
                width = width * 10 + (c - '0');
                c = (char)wvm_rd8(vm, fmt + ++i);
            }
        }
        if (c == '.') {
            prec = 0;
            c = (char)wvm_rd8(vm, fmt + ++i);
            if (c == '*') {
                prec = (int)format_arg(vm, &cursor, indirect);
                c = (char)wvm_rd8(vm, fmt + ++i);
            } else {
                while (c >= '0' && c <= '9') {
                    prec = prec * 10 + (c - '0');
                    c = (char)wvm_rd8(vm, fmt + ++i);
                }
            }
        }
        for (;;) {
            if (c == 'l' && wvm_rd8(vm, fmt + i + 1) == 'l') {
                is64 = 1;
                i++;
            } else if (c == 'I' && wvm_rd8(vm, fmt + i + 1) == '6' &&
                       wvm_rd8(vm, fmt + i + 2) == '4') {
                is64 = 1;
                i += 2;
            } else if (c != 'l' && c != 'h' && c != 'z' && c != 'j' &&
                       c != 't' && c != 'L') {
                break;
            }
            c = (char)wvm_rd8(vm, fmt + ++i);
        }
        i++; /* consome o conversor */

        switch (c) {
        case '%':
            sink_put(s, '%');
            break;
        case 'c':
            pad(s, ' ', left ? 0 : width - 1);
            sink_put(s, (char)format_arg(vm, &cursor, indirect));
            pad(s, ' ', left ? width - 1 : 0);
            break;
        case 's': {
            uint32_t p = format_arg(vm, &cursor, indirect);
            uint32_t n;

            if (p == 0) {
                static const char nul[] = "(null)";
                n = 6;
                if (prec >= 0 && (uint32_t)prec < n) {
                    n = (uint32_t)prec;
                }
                pad(s, ' ', left ? 0 : width - (int)n);
                for (len = 0; (uint32_t)len < n; len++) {
                    sink_put(s, nul[len]);
                }
            } else {
                n = guest_strlen(vm, p);
                if (prec >= 0 && (uint32_t)prec < n) {
                    n = (uint32_t)prec;
                }
                pad(s, ' ', left ? 0 : width - (int)n);
                for (len = 0; (uint32_t)len < n; len++) {
                    sink_put(s, (char)wvm_rd8(vm, p + (uint32_t)len));
                }
            }
            pad(s, ' ', left ? width - (int)n : 0);
            break;
        }
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o': case 'p': {
            const char *digits = "0123456789abcdef";
            uint32_t lo = format_arg(vm, &cursor, indirect), hi = 0;
            int prefix_len = 0, total;
            char prefix[3];

            if (c == 'p') {
                is64 = 0;
                alt = 1;
                c = 'x';
                zero = 0;
                prec = prec < 0 ? 8 : prec;
            }
            if (is64) {
                hi = format_arg(vm, &cursor, indirect);
            }
            value = ((uint64_t)hi << 32) | lo;
            if (c == 'd' || c == 'i') {
                int64_t sv = is64 ? (int64_t)value : (int64_t)(int32_t)lo;

                if (sv < 0) {
                    negative = 1;
                    value = (uint64_t)(-sv);
                } else {
                    value = (uint64_t)sv;
                }
            } else if (!is64) {
                value &= 0xFFFFFFFFu;
            }
            base = (c == 'x' || c == 'X') ? 16 : c == 'o' ? 8 : 10;
            upper = c == 'X';
            do {
                uint64_t digit;
                char d;

                value = wvm_udiv64(value, (uint64_t)base, &digit);
                d = digits[digit];
                tmp[len++] = (upper && d >= 'a') ? (char)(d - 32) : d;
            } while (value && len < 22);
            while (len < prec && len < 22) {
                tmp[len++] = '0';
            }
            if (negative) {
                prefix[prefix_len++] = '-';
            } else if (plus && (c == 'd' || c == 'i')) {
                prefix[prefix_len++] = '+';
            }
            if (alt && base == 16) {
                prefix[prefix_len++] = '0';
                prefix[prefix_len++] = upper ? 'X' : 'x';
            }
            if (zero && !left && prec < 0) {
                while (len + prefix_len < width && len < 22) {
                    tmp[len++] = '0';
                }
            }
            total = len + prefix_len;
            pad(s, ' ', left ? 0 : width - total);
            {
                int k;

                for (k = 0; k < prefix_len; k++) {
                    sink_put(s, prefix[k]);
                }
            }
            while (len > 0) {
                sink_put(s, tmp[--len]);
            }
            pad(s, ' ', left ? width - total : 0);
            break;
        }
        case 'f': case 'g': case 'e': case 'F': case 'G': case 'E':
            /* ponto flutuante nao suportado (sem FPU): consome 2 palavras */
            (void)format_arg(vm, &cursor, indirect);
            (void)format_arg(vm, &cursor, indirect);
            sink_put(s, '?');
            break;
        default:
            sink_put(s, '%');
            sink_put(s, c);
            break;
        }
    }
    return s->count;
}

/* ---------------------------------------------------------------- kernel32 */

static uint32_t api_ExitProcess(struct wvm *vm)
{
    vm->exit_code = wvm_arg(vm, 0);
    vm->running = 0;
    return 0;
}

static uint32_t api_TerminateProcess(struct wvm *vm)
{
    vm->exit_code = wvm_arg(vm, 1);
    vm->running = 0;
    return 0;
}

static uint32_t api_GetStdHandle(struct wvm *vm)
{
    uint32_t n = wvm_arg(vm, 0);

    return n == 0xFFFFFFF6u ? H_STDIN : n == 0xFFFFFFF5u ? H_STDOUT
         : n == 0xFFFFFFF4u ? H_STDERR : 0xFFFFFFFFu;
}

static uint32_t api_WriteFile(struct wvm *vm)
{
    uint32_t h = wvm_arg(vm, 0), buf = wvm_arg(vm, 1), n = wvm_arg(vm, 2);
    uint32_t written = wvm_arg(vm, 3);

    if (h != H_STDOUT && h != H_STDERR) {
        vm->last_error = 6; /* ERROR_INVALID_HANDLE: sem acesso a arquivos */
        return 0;
    }
    out_bytes(vm, buf, n);
    if (written) {
        wvm_wr32(vm, written, n);
    }
    return 1;
}

/* le uma linha (com eco e backspace) para o buffer guest */
static uint32_t read_line(struct wvm *vm, uint32_t buf, uint32_t max,
                          uint32_t *out_count)
{
    uint32_t n = 0;

    while (n < max) {
        int c = wait_char(vm);

        if (c < 0) {
            break;
        }
        if (c == 8 || c == 127) {
            if (n && wvm_rd8(vm, buf + n - 1) != '\n') {
                n--;
                out_text(vm, "\b \b");
            }
            continue;
        }
        if (c == '\r') {
            c = '\n';
        }
        out_char(vm, (char)c);
        if (c == '\n') {
            wvm_wr8(vm, buf + n++, '\r');
            if (n < max) {
                wvm_wr8(vm, buf + n++, '\n');
            }
            break;
        }
        wvm_wr8(vm, buf + n++, (uint8_t)c);
    }
    *out_count = n;
    return 1;
}

static uint32_t api_ReadFile(struct wvm *vm)
{
    uint32_t h = wvm_arg(vm, 0), buf = wvm_arg(vm, 1), n = wvm_arg(vm, 2);
    uint32_t got = 0, out = wvm_arg(vm, 3);

    if (h != H_STDIN) {
        vm->last_error = 6;
        return 0;
    }
    read_line(vm, buf, n, &got);
    if (out) {
        wvm_wr32(vm, out, got);
    }
    return 1;
}

static uint32_t api_Ok1(struct wvm *vm)
{
    (void)vm;
    return 1;
}

static uint32_t api_Zero(struct wvm *vm)
{
    (void)vm;
    return 0;
}

static uint32_t api_OnExit(struct wvm *vm)
{
    return wvm_arg(vm, 0);
}

static uint32_t crt_global_pointer(struct wvm *vm, uint32_t *address)
{
    if (*address == 0u) {
        *address = wvm_heap_alloc(vm, sizeof(uint32_t), 1);
        if (*address == 0u) {
            wvm_fail(vm, WINVM_ERR_NOMEM, 0, "CRT global allocation failed");
        }
    }
    return *address;
}

static uint32_t api_CrtFmode(struct wvm *vm)
{
    return crt_global_pointer(vm, &vm->crt_fmode_addr);
}

static uint32_t api_CrtCommode(struct wvm *vm)
{
    return crt_global_pointer(vm, &vm->crt_commode_addr);
}

static uint32_t api_CrtErrno(struct wvm *vm)
{
    return crt_global_pointer(vm, &vm->crt_errno_addr);
}

static void crt_set_errno(struct wvm *vm, uint32_t error)
{
    uint32_t address = crt_global_pointer(vm, &vm->crt_errno_addr);

    if (vm->pending_status < 0) {
        wvm_wr32(vm, address, error);
    }
}

static uint32_t api_mkdir(struct wvm *vm)
{
    char path[256];
    uint32_t length =
        wvm_read_cstring(vm, wvm_arg(vm, 0), path, sizeof(path));
    int error;

    if (vm->pending_status >= 0) {
        return 0xFFFFFFFFu;
    }
    if (length == 0u) {
        error = 2; /* ENOENT */
    } else if (length >= sizeof(path) - 1u) {
        error = 36; /* ENAMETOOLONG */
    } else if (vm->host->directory_create == 0) {
        error = 38; /* ENOSYS */
    } else {
        error = vm->host->directory_create(vm->host->context, path);
    }
    if (error != 0) {
        crt_set_errno(vm, (uint32_t)error);
        return 0xFFFFFFFFu;
    }
    return 0;
}

static uint32_t api_GetMainArgs(struct wvm *vm)
{
    uint32_t argc_out = wvm_arg(vm, 0);
    uint32_t argv_out = wvm_arg(vm, 1);
    uint32_t env_out = wvm_arg(vm, 2);
    uint32_t argv, env;

    if (!wvm_range_ok(vm, argc_out, 4) ||
        !wvm_range_ok(vm, argv_out, 4) ||
        !wvm_range_ok(vm, env_out, 4)) {
        wvm_fail(vm, WINVM_ERR_MEMORY, argc_out,
                 "invalid __getmainargs output pointer");
        return 0;
    }

    argv = wvm_heap_alloc(vm, 8, 1);
    env = wvm_heap_alloc(vm, 4, 1);
    if (argv == 0u || env == 0u) {
        wvm_fail(vm, WINVM_ERR_NOMEM, 0, "__getmainargs allocation failed");
        return 0;
    }

    wvm_wr32(vm, argv, vm->cmdline_addr);
    wvm_wr32(vm, argv_out, argv);
    wvm_wr32(vm, argc_out, 1);
    wvm_wr32(vm, env_out, env);
    return 0;
}

static uint32_t api_GetConsoleMode(struct wvm *vm)
{
    uint32_t out = wvm_arg(vm, 1);

    if (out) {
        wvm_wr32(vm, out, 0);
    }
    return 1;
}

static uint32_t api_GetCommandLineA(struct wvm *vm)
{
    return vm->cmdline_addr;
}

static uint32_t api_GetModuleHandleA(struct wvm *vm)
{
    return vm->image_base;
}

static uint32_t api_LoadLibraryA(struct wvm *vm)
{
    (void)wvm_arg(vm, 0);
    vm->last_error = 126u;
    return 0;
}

static uint32_t api_GetProcAddress(struct wvm *vm)
{
    (void)wvm_arg(vm, 1);
    vm->last_error = 127u;
    return 0;
}

static uint32_t api_GetModuleFileNameA(struct wvm *vm)
{
    static const char name[] = "C:\\PROGRAM.EXE";
    uint32_t buf = wvm_arg(vm, 1), cap = wvm_arg(vm, 2), n = sizeof(name) - 1;

    if (cap == 0) {
        return 0;
    }
    if (n >= cap) {
        n = cap - 1;
    }
    wvm_copy(gp(vm, buf, n + 1) ? vm->mem + buf : (uint8_t *)name, name, n);
    wvm_wr8(vm, buf + n, 0);
    return n;
}

static uint32_t api_GetStartupInfoA(struct wvm *vm)
{
    uint32_t p = wvm_arg(vm, 0);

    if (gp(vm, p, 68)) {
        wvm_fill(vm->mem + p, 0, 68);
        wvm_wr32(vm, p, 68);
    }
    return 0;
}

static uint32_t api_GetProcessHeap(struct wvm *vm)
{
    (void)vm;
    return H_PROCESS_HEAP;
}

static uint32_t api_HeapCreate(struct wvm *vm)
{
    (void)vm;
    return H_PROCESS_HEAP;
}

static uint32_t api_HeapAlloc(struct wvm *vm)
{
    return wvm_heap_alloc(vm, wvm_arg(vm, 2), (wvm_arg(vm, 1) & 8u) != 0);
}

static uint32_t api_HeapFree(struct wvm *vm)
{
    wvm_heap_free(vm, wvm_arg(vm, 2));
    return 1;
}

static uint32_t api_HeapReAlloc(struct wvm *vm)
{
    return heap_realloc(vm, wvm_arg(vm, 2), wvm_arg(vm, 3),
                        (wvm_arg(vm, 1) & 8u) != 0);
}

static uint32_t api_HeapSize(struct wvm *vm)
{
    return heap_size_of(vm, wvm_arg(vm, 2));
}

static uint32_t api_GlobalAlloc(struct wvm *vm)
{
    return wvm_heap_alloc(vm, wvm_arg(vm, 1), (wvm_arg(vm, 0) & 0x40u) != 0);
}

static uint32_t api_GlobalFree(struct wvm *vm)
{
    wvm_heap_free(vm, wvm_arg(vm, 0));
    return 0;
}

static uint32_t api_VirtualAlloc(struct wvm *vm)
{
    return wvm_heap_alloc(vm, wvm_arg(vm, 1), 1);
}

static uint32_t api_VirtualFree(struct wvm *vm)
{
    if ((wvm_arg(vm, 2) & 0x8000u) != 0) { /* MEM_RELEASE */
        wvm_heap_free(vm, wvm_arg(vm, 0));
    }
    return 1;
}

static uint32_t api_GetTickCount(struct wvm *vm)
{
    return ticks_ms(vm);
}

static uint32_t api_Sleep(struct wvm *vm)
{
    uint32_t ms = wvm_arg(vm, 0), start = ticks_ms(vm);

    if (!vm->host->milliseconds) {
        return 0;
    }
    while (ticks_ms(vm) - start < ms) {
        if (cancelled(vm)) {
            break;
        }
    }
    return 0;
}

static uint32_t api_QueryPerformanceCounter(struct wvm *vm)
{
    uint32_t out = wvm_arg(vm, 0), us = ticks_ms(vm) * 1000u;

    wvm_wr32(vm, out, us);
    wvm_wr32(vm, out + 4, 0);
    return 1;
}

static uint32_t api_QueryPerformanceFrequency(struct wvm *vm)
{
    uint32_t out = wvm_arg(vm, 0);

    wvm_wr32(vm, out, 1000000u);
    wvm_wr32(vm, out + 4, 0);
    return 1;
}

static uint32_t api_GetLastError(struct wvm *vm)
{
    return vm->last_error;
}

static uint32_t api_SetLastError(struct wvm *vm)
{
    vm->last_error = wvm_arg(vm, 0);
    return 0;
}

static uint32_t api_GetCurrentProcessId(struct wvm *vm)
{
    (void)vm;
    return 0x100;
}

static uint32_t api_GetCurrentThreadId(struct wvm *vm)
{
    (void)vm;
    return 0x101;
}

static uint32_t api_GetCurrentProcess(struct wvm *vm)
{
    (void)vm;
    return 0xFFFFFFFFu;
}

static uint32_t api_GetACP(struct wvm *vm)
{
    (void)vm;
    return 1252;
}

static uint32_t api_GetVersion(struct wvm *vm)
{
    (void)vm;
    return 0x00000105u; /* 5.1: o que programas simples costumam esperar */
}

static uint32_t api_lstrlenA(struct wvm *vm)
{
    return guest_strlen(vm, wvm_arg(vm, 0));
}

static uint32_t api_strnlen(struct wvm *vm)
{
    uint32_t address = wvm_arg(vm, 0);
    uint32_t limit = wvm_arg(vm, 1);
    uint32_t length = 0;

    while (length < limit && vm->pending_status < 0) {
        if (length > 0xffffffffu - address) {
            wvm_fail(vm, WINVM_ERR_MEMORY, address,
                     "acesso a memoria invalida");
            break;
        }
        if (wvm_rd8(vm, address + length) == 0) {
            break;
        }
        length++;
    }
    return length;
}

static uint32_t copy_string(struct wvm *vm, uint32_t dst, uint32_t src,
                            uint32_t dst_offset)
{
    uint32_t n = guest_strlen(vm, src);
    uint8_t *d = gp(vm, dst + dst_offset, n + 1);
    uint8_t *s = gp(vm, src, n + 1);

    if (d && s) {
        uint32_t i;

        for (i = 0; i <= n; i++) { /* origem/destino podem se sobrepor */
            d[i] = s[i];
        }
    }
    return dst;
}

static uint32_t api_strcpy(struct wvm *vm)
{
    return copy_string(vm, wvm_arg(vm, 0), wvm_arg(vm, 1), 0);
}

static uint32_t api_strcat(struct wvm *vm)
{
    uint32_t dst = wvm_arg(vm, 0);

    return copy_string(vm, dst, wvm_arg(vm, 1), guest_strlen(vm, dst));
}

static int compare_strings(struct wvm *vm, uint32_t a, uint32_t b,
                           uint32_t limit, int nocase)
{
    uint32_t i;

    for (i = 0; i < limit && vm->pending_status < 0; i++) {
        int x = wvm_rd8(vm, a + i), y = wvm_rd8(vm, b + i);

        if (nocase) {
            x = (x >= 'A' && x <= 'Z') ? x + 32 : x;
            y = (y >= 'A' && y <= 'Z') ? y + 32 : y;
        }
        if (x != y) {
            return x - y;
        }
        if (x == 0) {
            break;
        }
    }
    return 0;
}

static uint32_t api_strcmp(struct wvm *vm)
{
    return (uint32_t)compare_strings(vm, wvm_arg(vm, 0), wvm_arg(vm, 1),
                                     0xFFFFFFFFu, 0);
}

static uint32_t api_stricmp(struct wvm *vm)
{
    return (uint32_t)compare_strings(vm, wvm_arg(vm, 0), wvm_arg(vm, 1),
                                     0xFFFFFFFFu, 1);
}

static uint32_t api_strncmp(struct wvm *vm)
{
    return (uint32_t)compare_strings(vm, wvm_arg(vm, 0), wvm_arg(vm, 1),
                                     wvm_arg(vm, 2), 0);
}

static uint32_t api_strnicmp(struct wvm *vm)
{
    return (uint32_t)compare_strings(vm, wvm_arg(vm, 0), wvm_arg(vm, 1),
                                     wvm_arg(vm, 2), 1);
}

static uint32_t api_tolower(struct wvm *vm)
{
    uint32_t character = wvm_arg(vm, 0);
    if (character >= 'A' && character <= 'Z') {
        character += 'a' - 'A';
    }
    return character;
}

static uint32_t api_toupper(struct wvm *vm)
{
    uint32_t character = wvm_arg(vm, 0);
    if (character >= 'a' && character <= 'z') {
        character -= 'a' - 'A';
    }
    return character;
}

static uint32_t api_strncpy(struct wvm *vm)
{
    uint32_t dst = wvm_arg(vm, 0), src = wvm_arg(vm, 1), n = wvm_arg(vm, 2);
    uint32_t i;
    int ended = 0;

    if (!gp(vm, dst, n)) {
        return dst;
    }
    for (i = 0; i < n; i++) {
        uint8_t c = ended ? 0 : wvm_rd8(vm, src + i);

        if (c == 0) {
            ended = 1;
        }
        vm->mem[dst + i] = c;
    }
    return dst;
}

static uint32_t api_strchr(struct wvm *vm)
{
    uint32_t s = wvm_arg(vm, 0), i;
    uint8_t want = (uint8_t)wvm_arg(vm, 1);

    for (i = 0; i < 0x100000u && vm->pending_status < 0; i++) {
        uint8_t c = wvm_rd8(vm, s + i);

        if (c == want) {
            return s + i;
        }
        if (c == 0) {
            break;
        }
    }
    return 0;
}

static uint32_t api_memcpy(struct wvm *vm)
{
    uint32_t dst = wvm_arg(vm, 0), src = wvm_arg(vm, 1), n = wvm_arg(vm, 2);
    uint8_t *d = gp(vm, dst, n), *s = gp(vm, src, n);
    uint32_t i;

    if (d && s) { /* memmove-seguro: escolhe a direcao */
        if (dst <= src) {
            for (i = 0; i < n; i++) {
                d[i] = s[i];
            }
        } else {
            for (i = n; i > 0; i--) {
                d[i - 1] = s[i - 1];
            }
        }
    }
    return dst;
}

static uint32_t api_memset(struct wvm *vm)
{
    uint32_t dst = wvm_arg(vm, 0), n = wvm_arg(vm, 2);
    uint8_t *d = gp(vm, dst, n);

    if (d) {
        wvm_fill(d, (uint8_t)wvm_arg(vm, 1), n);
    }
    return dst;
}

static uint32_t api_memcmp(struct wvm *vm)
{
    uint32_t a = wvm_arg(vm, 0), b = wvm_arg(vm, 1), n = wvm_arg(vm, 2), i;
    uint8_t *pa = gp(vm, a, n), *pb = gp(vm, b, n);

    for (i = 0; pa && pb && i < n; i++) {
        if (pa[i] != pb[i]) {
            return (uint32_t)((int)pa[i] - (int)pb[i]);
        }
    }
    return 0;
}

static uint32_t api_malloc(struct wvm *vm)
{
    return wvm_heap_alloc(vm, wvm_arg(vm, 0), 0);
}

static uint32_t api_strdup(struct wvm *vm)
{
    uint32_t source = wvm_arg(vm, 0);
    uint32_t length = guest_strlen(vm, source);
    uint32_t copy;

    if (vm->pending_status >= 0 || length == 0xffffffffu) {
        return 0u;
    }
    copy = wvm_heap_alloc(vm, length + 1u, 0);
    if (copy == 0u) {
        return 0u;
    }
    (void)copy_string(vm, copy, source, 0u);
    return vm->pending_status < 0 ? copy : 0u;
}

static uint32_t api_calloc(struct wvm *vm)
{
    uint32_t a = wvm_arg(vm, 0), b = wvm_arg(vm, 1);

    if (a && b > 0xFFFFFFFFu / a) {
        return 0;
    }
    return wvm_heap_alloc(vm, a * b, 1);
}

static uint32_t api_realloc(struct wvm *vm)
{
    return heap_realloc(vm, wvm_arg(vm, 0), wvm_arg(vm, 1), 0);
}

static uint32_t api_free(struct wvm *vm)
{
    wvm_heap_free(vm, wvm_arg(vm, 0));
    return 0;
}

static struct wvm_file *guest_file(struct wvm *vm, uint32_t handle)
{
    if (handle < 0x40000u || ((handle - 0x40000u) & 3u) != 0u) {
        return 0;
    }
    uint32_t index = (handle - 0x40000u) / 4u;
    if (index >= WVM_MAX_OPEN_FILES || vm->files[index].open == 0u) {
        return 0;
    }
    return &vm->files[index];
}

static uint32_t api_fopen(struct wvm *vm)
{
    char name[256];
    char mode[8];
    uint32_t name_length =
        wvm_read_cstring(vm, wvm_arg(vm, 0), name, sizeof(name));
    uint32_t mode_length =
        wvm_read_cstring(vm, wvm_arg(vm, 1), mode, sizeof(mode));
    if (vm->pending_status >= 0 || name_length == 0u ||
        name_length >= sizeof(name) - 1u || mode_length == 0u ||
        mode_length >= sizeof(mode) - 1u || mode[0] != 'r' ||
        vm->host->file_size == 0 || vm->host->file_read == 0) {
        return 0u;
    }

    uint32_t index;
    for (index = 0u; index < WVM_MAX_OPEN_FILES; ++index) {
        if (vm->files[index].open == 0u) {
            break;
        }
    }
    if (index == WVM_MAX_OPEN_FILES) {
        return 0u;
    }
    uint32_t size = 0u;
    if (!vm->host->file_size(vm->host->context, name, &size) ||
        size > vm->mem_size / 2u) {
        return 0u;
    }
    uint32_t buffer = wvm_heap_alloc(vm, size, 0);
    if (buffer == 0u) {
        return 0u;
    }
    uint32_t loaded_size = 0u;
    if (!vm->host->file_read(vm->host->context, name, vm->mem + buffer,
                             size, &loaded_size) ||
        loaded_size != size) {
        wvm_heap_free(vm, buffer);
        return 0u;
    }
    vm->files[index] = (struct wvm_file){
        .buffer = buffer, .size = size, .position = 0u, .open = 1u,
    };
    return 0x40000u + index * 4u;
}

static uint32_t api_fread(struct wvm *vm)
{
    uint32_t output = wvm_arg(vm, 0);
    uint32_t item_size = wvm_arg(vm, 1);
    uint32_t item_count = wvm_arg(vm, 2);
    struct wvm_file *file = guest_file(vm, wvm_arg(vm, 3));
    if (file == 0 || item_size == 0u || item_count == 0u ||
        item_count > 0xffffffffu / item_size) {
        return 0u;
    }
    uint32_t requested = item_size * item_count;
    uint32_t available = file->size - file->position;
    uint32_t copied = requested < available ? requested : available;
    if (copied == 0u) {
        return 0u;
    }
    uint8_t *destination = gp(vm, output, copied);
    if (destination == 0) {
        return 0u;
    }
    wvm_copy(destination, vm->mem + file->buffer + file->position, copied);
    file->position += copied;
    return copied / item_size;
}

static uint32_t api_fseek(struct wvm *vm)
{
    struct wvm_file *file = guest_file(vm, wvm_arg(vm, 0));
    int32_t offset = (int32_t)wvm_arg(vm, 1);
    uint32_t origin = wvm_arg(vm, 2);
    if (file == 0 || origin > 2u) {
        return 1u;
    }
    uint32_t base = origin == 0u ? 0u
                    : origin == 1u ? file->position : file->size;
    uint32_t position;
    if (offset < 0) {
        uint32_t magnitude = 0u - (uint32_t)offset;
        if (magnitude > base) {
            return 1u;
        }
        position = base - magnitude;
    } else {
        if ((uint32_t)offset > file->size - base) {
            return 1u;
        }
        position = base + (uint32_t)offset;
    }
    file->position = position;
    return 0u;
}

static uint32_t api_ftell(struct wvm *vm)
{
    struct wvm_file *file = guest_file(vm, wvm_arg(vm, 0));
    return file != 0 ? file->position : 0xffffffffu;
}

static int crt_init_schedule_next(struct wvm *vm)
{
    while (vm->crt_init_next < vm->crt_init_end) {
        uint32_t callback = wvm_rd32(vm, vm->crt_init_next);
        vm->crt_init_next += 4u;
        if (vm->pending_status >= 0) {
            return 0;
        }
        if (callback == 0u) {
            continue;
        }
        if (!wvm_range_ok(vm, callback, 1u)) {
            wvm_fail(vm, WINVM_ERR_MEMORY, callback,
                     "inicializador CRT fora da memoria");
            return 0;
        }
        vm->r[ESP] = vm->crt_init_stack - 4u;
        wvm_wr32(vm, vm->r[ESP],
                 vm->thunk_base + WVM_GUI_RETURN_OFFSET);
        vm->eip = callback;
        return 1;
    }

    vm->r[ESP] = vm->crt_init_stack + 4u;
    vm->eip = vm->crt_init_return;
    vm->crt_init_active = 0u;
    return 0;
}

static uint32_t api_initterm(struct wvm *vm)
{
    uint32_t first = wvm_arg(vm, 0);
    uint32_t last = wvm_arg(vm, 1);
    if (first == last) {
        return 0u;
    }
    if (vm->crt_init_active != 0u || last < first ||
        ((last - first) & 3u) != 0u || !gp(vm, first, last - first)) {
        if (vm->pending_status < 0) {
            wvm_fail(vm, WINVM_ERR_API, first,
                     "intervalo CRT de inicializacao invalido");
        }
        return 0u;
    }
    vm->crt_init_next = first;
    vm->crt_init_end = last;
    vm->crt_init_stack = vm->r[ESP];
    vm->crt_init_return = wvm_rd32(vm, vm->r[ESP]);
    if (vm->pending_status >= 0) {
        return 0u;
    }
    vm->crt_init_active = 1u;
    if (crt_init_schedule_next(vm)) {
        vm->gui_api_transfer = 1u;
    }
    return 0u;
}

static uint32_t api_fclose(struct wvm *vm)
{
    struct wvm_file *file = guest_file(vm, wvm_arg(vm, 0));
    if (file == 0) {
        return 0xffffffffu;
    }
    wvm_heap_free(vm, file->buffer);
    *file = (struct wvm_file){0};
    return 0u;
}

static uint32_t api_fflush(struct wvm *vm)
{
    (void)vm;
    return 0u;
}

static uint32_t api_feof(struct wvm *vm)
{
    struct wvm_file *file = guest_file(vm, wvm_arg(vm, 0));
    return file != 0 && file->position >= file->size;
}

static uint32_t api_ferror(struct wvm *vm)
{
    (void)vm;
    return 0u;
}

static uint32_t api_atoi(struct wvm *vm)
{
    uint32_t p = wvm_arg(vm, 0), i = 0;
    int neg = 0;
    int32_t v = 0;

    while (wvm_rd8(vm, p + i) == ' ' || wvm_rd8(vm, p + i) == '\t') {
        i++;
    }
    if (wvm_rd8(vm, p + i) == '-' || wvm_rd8(vm, p + i) == '+') {
        neg = wvm_rd8(vm, p + i) == '-';
        i++;
    }
    for (; i < 32; i++) {
        uint8_t c = wvm_rd8(vm, p + i);

        if (c < '0' || c > '9') {
            break;
        }
        v = v * 10 + (c - '0');
    }
    return (uint32_t)(neg ? -v : v);
}

static uint32_t api_abs(struct wvm *vm)
{
    int32_t v = (int32_t)wvm_arg(vm, 0);

    return (uint32_t)(v < 0 ? -v : v);
}

static uint32_t api_rand(struct wvm *vm)
{
    vm->rand_state = vm->rand_state * 214013u + 2531011u;
    return (vm->rand_state >> 16) & 0x7FFFu;
}

static uint32_t api_srand(struct wvm *vm)
{
    vm->rand_state = wvm_arg(vm, 0);
    return 0;
}

static uint32_t api_exit(struct wvm *vm)
{
    vm->exit_code = wvm_arg(vm, 0);
    vm->running = 0;
    return 0;
}

static uint32_t api_putchar(struct wvm *vm)
{
    uint32_t c = wvm_arg(vm, 0) & 0xFFu;

    out_char(vm, (char)c);
    return c;
}

static uint32_t api_fputc(struct wvm *vm)
{
    uint32_t c = wvm_arg(vm, 0) & 0xFFu;

    (void)wvm_arg(vm, 1);
    out_char(vm, (char)c);
    return c;
}

static uint32_t api_puts(struct wvm *vm)
{
    uint32_t p = wvm_arg(vm, 0), n = guest_strlen(vm, p);

    out_bytes(vm, p, n);
    out_char(vm, '\n');
    return 1;
}

static uint32_t api_getchar(struct wvm *vm)
{
    int c = wait_char(vm);

    if (c == '\r') {
        c = '\n';
    }
    if (c >= 0) {
        out_char(vm, (char)c);
    }
    return (uint32_t)c;
}

static uint32_t api_printf(struct wvm *vm)
{
    struct sink s = {vm, 0, 0, 0, 0};

    return format(vm, wvm_arg(vm, 0), 1, 0u, &s);
}

static uint32_t api_sprintf(struct wvm *vm)
{
    uint32_t dst = wvm_arg(vm, 0);
    struct sink s = {vm, dst, 0, 0, 0};
    uint32_t n = format(vm, wvm_arg(vm, 1), 2, 0u, &s);

    wvm_wr8(vm, dst + n, 0);
    return n;
}

static uint32_t api_vsnprintf(struct wvm *vm)
{
    uint32_t destination = wvm_arg(vm, 0);
    uint32_t capacity = wvm_arg(vm, 1);
    uint32_t format_address = wvm_arg(vm, 2);
    uint32_t cursor = wvm_arg(vm, 3);
    struct sink sink = {vm, destination, 0, 0, 1};

    if (capacity != 0u && gp(vm, destination, capacity) == 0) {
        return 0xffffffffu;
    }
    sink.write_limit = capacity == 0u ? 0u : capacity - 1u;
    (void)format(vm, format_address, cursor, 1u, &sink);
    if (vm->pending_status >= 0) {
        return 0xffffffffu;
    }
    if (capacity != 0u) {
        wvm_wr8(vm, destination +
                         (sink.count < capacity ? sink.count : capacity - 1u),
                0u);
    }
    return sink.count >= capacity && sink.count != 0u
               ? 0xffffffffu
               : sink.count;
}

/* ---------------------------------------------------------------- user32 */

static uint8_t gdi_color(uint32_t color)
{
    static const uint8_t palette[16][3] = {
        {0, 0, 0},       {0, 0, 128},     {0, 128, 0},     {0, 128, 128},
        {128, 0, 0},     {128, 0, 128},   {128, 128, 0},   {192, 192, 192},
        {128, 128, 128}, {0, 0, 255},     {0, 255, 0},     {0, 255, 255},
        {255, 0, 0},     {255, 0, 255},   {255, 255, 0},   {255, 255, 255},
    };
    uint32_t red = color & 0xffu;
    uint32_t green = (color >> 8) & 0xffu;
    uint32_t blue = (color >> 16) & 0xffu;
    uint32_t best_distance = 0xffffffffu;
    uint8_t best = 0u;

    for (uint8_t index = 0u; index < 16u; ++index) {
        int32_t dr = (int32_t)red - palette[index][0];
        int32_t dg = (int32_t)green - palette[index][1];
        int32_t db = (int32_t)blue - palette[index][2];
        uint32_t distance =
            (uint32_t)(dr * dr + dg * dg + db * db);
        if (distance < best_distance) {
            best_distance = distance;
            best = index;
        }
    }
    return best;
}

static void gui_queue_message(struct wvm *vm, uint32_t message,
                              uint32_t wparam, uint32_t lparam,
                              int32_t x, int32_t y)
{
    if (vm->gui_queue_count == WVM_GUI_QUEUE_SIZE) {
        return;
    }
    uint32_t tail =
        (vm->gui_queue_head + vm->gui_queue_count) % WVM_GUI_QUEUE_SIZE;
    vm->gui_queue[tail] = (struct wvm_gui_message){
        .hwnd = vm->gui_hwnd,
        .message = message,
        .wparam = wparam,
        .lparam = lparam,
        .x = x,
        .y = y,
    };
    ++vm->gui_queue_count;
}

static int gui_queue_host_event(struct wvm *vm)
{
    struct winvm_gui_event event;

    if (vm->host->gui_poll == 0 ||
        !vm->host->gui_poll(vm->host->context, &event)) {
        return 0;
    }
    uint32_t lparam = (uint16_t)event.x |
                      ((uint32_t)(uint16_t)event.y << 16);
    gui_queue_message(vm, event.message, event.wparam, lparam,
                      event.x, event.y);
    return 1;
}

static uint32_t register_gui_class(struct wvm *vm, uint32_t wc,
                                   uint32_t size, uint32_t proc_offset,
                                   uint32_t name_offset)
{
    if (!gp(vm, wc, size)) {
        return 0u;
    }
    if (vm->gui_class_count == WVM_MAX_GUI_CLASSES) {
        vm->last_error = 8u;
        return 0u;
    }
    uint32_t proc = wvm_rd32(vm, wc + proc_offset);
    uint32_t name_address = wvm_rd32(vm, wc + name_offset);
    char name[32];
    if (name_address == 0u) {
        vm->last_error = 87u;
        return 0u;
    }
    wvm_read_cstring(vm, name_address, name, sizeof(name));
    if (vm->pending_status >= 0) {
        return 0u;
    }
    if (name[0] == '\0') {
        vm->last_error = 87u;
        return 0u;
    }
    for (uint32_t index = 0u; index < vm->gui_class_count; ++index) {
        if (wvm_streq_nocase(vm->gui_classes[index].name, name)) {
            vm->gui_classes[index].window_proc = proc;
            return index + 1u;
        }
    }
    struct wvm_gui_class *gui_class =
        &vm->gui_classes[vm->gui_class_count];
    uint32_t index = 0u;
    while (name[index] != '\0' && index + 1u < sizeof(gui_class->name)) {
        gui_class->name[index] = name[index];
        ++index;
    }
    gui_class->name[index] = '\0';
    gui_class->window_proc = proc;
    ++vm->gui_class_count;
    return vm->gui_class_count;
}

static uint32_t api_RegisterClassA(struct wvm *vm)
{
    return register_gui_class(vm, wvm_arg(vm, 0), 40u, 4u, 36u);
}

static uint32_t api_RegisterClassExA(struct wvm *vm)
{
    uint32_t wc = wvm_arg(vm, 0);
    if (!gp(vm, wc, 4u)) {
        return 0u;
    }
    if (wvm_rd32(vm, wc) < 48u) {
        vm->last_error = 87u;
        return 0u;
    }
    return register_gui_class(vm, wc, 48u, 8u, 40u);
}

static uint32_t gui_create_window(struct wvm *vm, uint32_t argument_offset)
{
    uint32_t class_address = wvm_arg(vm, argument_offset);
    uint32_t title_address = wvm_arg(vm, argument_offset + 1u);
    uint32_t width = wvm_arg(vm, argument_offset + 5u);
    uint32_t height = wvm_arg(vm, argument_offset + 6u);
    char class_name[32];
    char title[48];
    if (class_address == 0u) {
        vm->last_error = 1411u;
        return 0u;
    }
    wvm_read_cstring(vm, class_address, class_name, sizeof(class_name));
    if (title_address == 0u) {
        title[0] = '\0';
    } else {
        wvm_read_cstring(vm, title_address, title, sizeof(title));
    }
    if (vm->pending_status >= 0) {
        return 0u;
    }
    for (uint32_t index = 0u; index < vm->gui_class_count; ++index) {
        if (!wvm_streq_nocase(vm->gui_classes[index].name, class_name)) {
            continue;
        }
        if (vm->host->gui_open == 0 ||
            !vm->host->gui_open(vm->host->context, title, width, height)) {
            vm->last_error = 8u;
            return 0u;
        }
        vm->gui_window_proc = vm->gui_classes[index].window_proc;
        vm->gui_window_open = 1u;
        vm->gui_window_visible = 0u;
        vm->gui_hwnd = 0x10000u;
        vm->gui_width = width;
        vm->gui_height = height;
        gui_queue_message(vm, 0x0001u, 0u, 0u, 0, 0); /* WM_CREATE */
        gui_queue_message(vm, 0x0005u, 0u,
                          (width & 0xffffu) | (height << 16), 0, 0);
        return vm->gui_hwnd;
    }
    vm->last_error = 1411u;
    return 0u;
}

static uint32_t api_CreateWindowExA(struct wvm *vm)
{
    return gui_create_window(vm, 1u);
}

static uint32_t api_CreateWindowA(struct wvm *vm)
{
    return gui_create_window(vm, 0u);
}

static uint32_t api_ShowWindow(struct wvm *vm)
{
    uint32_t was_visible = vm->gui_window_visible;
    vm->gui_window_visible = 1u;
    gui_queue_message(vm, 0x0018u, 1u, 0u, 0, 0); /* WM_SHOWWINDOW */
    if (vm->host->gui_present != 0) {
        vm->host->gui_present(vm->host->context);
    }
    return was_visible;
}

static uint32_t api_UpdateWindow(struct wvm *vm)
{
    gui_queue_message(vm, 0x000fu, 0u, 0u, 0, 0); /* WM_PAINT */
    if (vm->host->gui_present != 0) {
        vm->host->gui_present(vm->host->context);
    }
    return 1u;
}

static int gui_dequeue_message(struct wvm *vm, uint32_t output, int remove)
{
    struct wvm_gui_message message =
        vm->gui_queue[vm->gui_queue_head];
    wvm_wr32(vm, output, message.hwnd);
    wvm_wr32(vm, output + 4u, message.message);
    wvm_wr32(vm, output + 8u, message.wparam);
    wvm_wr32(vm, output + 12u, message.lparam);
    wvm_wr32(vm, output + 16u, ticks_ms(vm));
    wvm_wr32(vm, output + 20u, (uint32_t)message.x);
    wvm_wr32(vm, output + 24u, (uint32_t)message.y);
    if (remove != 0) {
        vm->gui_queue_head =
            (vm->gui_queue_head + 1u) % WVM_GUI_QUEUE_SIZE;
        --vm->gui_queue_count;
    }
    return message.message == 0u ? 0 : 1;
}

static uint32_t api_GetMessageA(struct wvm *vm)
{
    uint32_t output = wvm_arg(vm, 0);
    if (!gp(vm, output, 28u)) {
        return 0u;
    }
    if (vm->host->gui_poll == 0) {
        return 0u;
    }
    for (;;) {
        if (vm->gui_queue_count == 0u) {
            if (!gui_queue_host_event(vm)) {
                if (cancelled(vm)) {
                    return 0u;
                }
                if (vm->host->gui_wait != 0) {
                    vm->host->gui_wait(vm->host->context);
                }
                continue;
            }
        }
        return gui_dequeue_message(vm, output, 1);
    }
}

static uint32_t api_PeekMessageA(struct wvm *vm)
{
    uint32_t output = wvm_arg(vm, 0);
    if (!gp(vm, output, 28u)) {
        return 0u;
    }
    if (vm->gui_queue_count == 0u) {
        (void)gui_queue_host_event(vm);
    }
    if (vm->gui_queue_count == 0u) {
        return 0u;
    }
    (void)gui_dequeue_message(vm, output, (wvm_arg(vm, 4) & 1u) != 0u);
    return 1u;
}

static uint32_t api_TranslateMessage(struct wvm *vm)
{
    uint32_t msg = wvm_arg(vm, 0);
    if (gp(vm, msg, 28u) && wvm_rd32(vm, msg + 4u) == 0x0100u) {
        gui_queue_message(vm, 0x0102u, wvm_rd32(vm, msg + 8u), 0u, 0, 0);
    }
    return 1u;
}

static uint32_t api_DispatchMessageA(struct wvm *vm)
{
    uint32_t msg = wvm_arg(vm, 0);
    if (!gp(vm, msg, 28u) || vm->gui_window_proc == 0u ||
        vm->gui_callback_active != 0u) {
        return 0u;
    }
    if (vm->r[ESP] < 20u) {
        wvm_fail(vm, WINVM_ERR_MEMORY, vm->r[ESP],
                 "pilha insuficiente para callback de janela");
        return 0u;
    }
    uint32_t return_address = wvm_rd32(vm, vm->r[ESP]);
    uint32_t callback_stack = vm->r[ESP] - 20u;
    if (!gp(vm, callback_stack, 20u)) {
        return 0u;
    }
    wvm_wr32(vm, callback_stack, vm->thunk_base + WVM_GUI_RETURN_OFFSET);
    wvm_wr32(vm, callback_stack + 4u, wvm_rd32(vm, msg));
    wvm_wr32(vm, callback_stack + 8u, wvm_rd32(vm, msg + 4u));
    wvm_wr32(vm, callback_stack + 12u, wvm_rd32(vm, msg + 8u));
    wvm_wr32(vm, callback_stack + 16u, wvm_rd32(vm, msg + 12u));
    vm->gui_callback_esp = vm->r[ESP];
    vm->gui_callback_return = return_address;
    vm->gui_callback_active = 1u;
    vm->gui_api_transfer = 1u;
    vm->r[ESP] = callback_stack;
    vm->eip = vm->gui_window_proc;
    return 0u;
}

static uint32_t api_DefWindowProcA(struct wvm *vm)
{
    uint32_t message = wvm_arg(vm, 1);
    if (message == 0x0010u) { /* WM_CLOSE */
        gui_queue_message(vm, 0x0002u, 0u, 0u, 0, 0); /* WM_DESTROY */
    }
    if (message == 0x0014u) { /* WM_ERASEBKGND */
        return 1u;
    }
    return 0u;
}

static uint32_t api_PostQuitMessage(struct wvm *vm)
{
    vm->exit_code = wvm_arg(vm, 0);
    gui_queue_message(vm, 0u, vm->exit_code, 0u, 0, 0);
    return 0u;
}

static uint32_t api_DestroyWindow(struct wvm *vm)
{
    (void)wvm_arg(vm, 0);
    gui_queue_message(vm, 0x0002u, 0u, 0u, 0, 0);
    return 1u;
}

static uint32_t api_GetDC(struct wvm *vm)
{
    return wvm_arg(vm, 0) == vm->gui_hwnd ? 0x20000u : 0u;
}

static uint32_t api_ReleaseDC(struct wvm *vm)
{
    (void)vm;
    return 1u;
}

static uint32_t api_AdjustWindowRect(struct wvm *vm)
{
    uint32_t rect = wvm_arg(vm, 0);
    if (!gp(vm, rect, 16u)) {
        return 0u;
    }
    wvm_wr32(vm, rect, wvm_rd32(vm, rect) - 3u);
    wvm_wr32(vm, rect + 4u, wvm_rd32(vm, rect + 4u) - 17u);
    wvm_wr32(vm, rect + 8u, wvm_rd32(vm, rect + 8u) + 3u);
    wvm_wr32(vm, rect + 12u, wvm_rd32(vm, rect + 12u) + 3u);
    return 1u;
}

static uint32_t api_SetWindowTextA(struct wvm *vm)
{
    char title[48];
    wvm_read_cstring(vm, wvm_arg(vm, 1), title, sizeof(title));
    if (vm->pending_status >= 0) {
        return 0u;
    }
    if (vm->host->gui_set_title != 0) {
        vm->host->gui_set_title(vm->host->context, title);
    }
    return 1u;
}

static uint32_t api_StretchDIBits(struct wvm *vm)
{
    int32_t dest_x = (int32_t)wvm_arg(vm, 1);
    int32_t dest_y = (int32_t)wvm_arg(vm, 2);
    int32_t dest_width = (int32_t)wvm_arg(vm, 3);
    int32_t dest_height = (int32_t)wvm_arg(vm, 4);
    uint32_t source_x = wvm_arg(vm, 5);
    uint32_t source_y = wvm_arg(vm, 6);
    uint32_t source_width = wvm_arg(vm, 7);
    uint32_t source_height = wvm_arg(vm, 8);
    uint32_t bits = wvm_arg(vm, 9);
    uint32_t info = wvm_arg(vm, 10);
    uint8_t *header = gp(vm, info, 40u);
    if (header == 0 || vm->host->gui_blit_rgb32 == 0 ||
        dest_width <= 0 || dest_height <= 0 || source_x != 0u ||
        source_y != 0u || wvm_arg(vm, 11) != 0u ||
        wvm_arg(vm, 12) != 0x00cc0020u) {
        return 0u;
    }
    uint32_t header_size = wvm_rd32(vm, info);
    int32_t bitmap_width = (int32_t)wvm_rd32(vm, info + 4u);
    int32_t bitmap_height = (int32_t)wvm_rd32(vm, info + 8u);
    uint32_t planes = wvm_rd16(vm, info + 12u);
    uint32_t bits_per_pixel = wvm_rd16(vm, info + 14u);
    uint32_t compression = wvm_rd32(vm, info + 16u);
    int top_down = bitmap_height < 0;
    uint32_t absolute_height =
        top_down ? 0u - (uint32_t)bitmap_height : (uint32_t)bitmap_height;
    if (header_size < 40u || bitmap_width <= 0 || bitmap_height == 0 ||
        absolute_height == 0u || planes != 1u ||
        bits_per_pixel != 32u || compression != 0u ||
        (uint32_t)bitmap_width > 640u ||
        absolute_height > 480u ||
        source_width != (uint32_t)bitmap_width ||
        source_height != absolute_height) {
        return 0u;
    }
    uint32_t stride = (uint32_t)bitmap_width * 4u;
    uint32_t data_size = stride * source_height;
    uint8_t *pixels = gp(vm, bits, data_size);
    if (pixels == 0) {
        return 0u;
    }
    vm->host->gui_blit_rgb32(vm->host->context, dest_x, dest_y,
                             (uint32_t)dest_width, (uint32_t)dest_height,
                             pixels, source_width, source_height, stride,
                             top_down);
    return (uint32_t)dest_height;
}

static uint32_t api_SwapBuffers(struct wvm *vm)
{
    if (vm->host->gui_present != 0) {
        vm->host->gui_present(vm->host->context);
    }
    return 1u;
}

static uint32_t api_BeginPaint(struct wvm *vm)
{
    uint32_t hwnd = wvm_arg(vm, 0);
    uint32_t paint = wvm_arg(vm, 1);
    if (hwnd != vm->gui_hwnd || !gp(vm, paint, 64u)) {
        return 0u;
    }
    wvm_fill(vm->mem + paint, 0u, 64u);
    wvm_wr32(vm, paint, 0x20000u);
    return 0x20000u;
}

static uint32_t api_EndPaint(struct wvm *vm)
{
    if (vm->host->gui_present != 0) {
        vm->host->gui_present(vm->host->context);
    }
    return 1u;
}

static uint32_t api_FillRect(struct wvm *vm)
{
    uint32_t rect = wvm_arg(vm, 1);
    uint32_t brush = wvm_arg(vm, 2);
    if (!gp(vm, rect, 16u) || brush < 0x30000u ||
        ((brush - 0x30000u) & 3u) != 0u ||
        (brush - 0x30000u) / 4u >= vm->gui_brush_count) {
        return 0u;
    }
    int32_t left = (int32_t)wvm_rd32(vm, rect);
    int32_t top = (int32_t)wvm_rd32(vm, rect + 4u);
    int32_t right = (int32_t)wvm_rd32(vm, rect + 8u);
    int32_t bottom = (int32_t)wvm_rd32(vm, rect + 12u);
    if (right <= left || bottom <= top) {
        return 0u;
    }
    if (vm->host->gui_fill_rect != 0) {
        vm->host->gui_fill_rect(
            vm->host->context, left, top,
            (uint32_t)right - (uint32_t)left,
            (uint32_t)bottom - (uint32_t)top,
            vm->gui_brush_colors[(brush - 0x30000u) / 4u]);
    }
    return 1u;
}

static uint32_t api_TextOutA(struct wvm *vm)
{
    int32_t x = (int32_t)wvm_arg(vm, 1);
    int32_t y = (int32_t)wvm_arg(vm, 2);
    uint32_t text_address = wvm_arg(vm, 3);
    uint32_t length = wvm_arg(vm, 4);
    char text[128];
    if (length >= sizeof(text) ||
        !gp(vm, text_address, length)) {
        return 0u;
    }
    for (uint32_t index = 0u; index < length; ++index) {
        text[index] = (char)wvm_rd8(vm, text_address + index);
    }
    text[length] = '\0';
    if (vm->host->gui_draw_text != 0) {
        vm->host->gui_draw_text(vm->host->context, x, y, text,
                                gdi_color(vm->gui_text_color));
    }
    return 1u;
}

static uint32_t api_SetTextColor(struct wvm *vm)
{
    uint32_t previous = vm->gui_text_color;
    vm->gui_text_color = wvm_arg(vm, 1);
    return previous;
}

static uint32_t api_SetBkColor(struct wvm *vm)
{
    uint32_t previous = vm->gui_bg_color;
    vm->gui_bg_color = wvm_arg(vm, 1);
    return previous;
}

static uint32_t api_CreateSolidBrush(struct wvm *vm)
{
    if (vm->gui_brush_count == 16u) {
        vm->last_error = 8u;
        return 0u;
    }
    uint32_t index = vm->gui_brush_count++;
    vm->gui_brush_colors[index] = gdi_color(wvm_arg(vm, 0));
    return 0x30000u + index * 4u;
}

static uint32_t api_DeleteObject(struct wvm *vm)
{
    uint32_t handle = wvm_arg(vm, 0);
    return handle >= 0x30000u &&
                   (handle - 0x30000u) / 4u < vm->gui_brush_count
               ? 1u : 0u;
}

static uint32_t api_Rectangle(struct wvm *vm)
{
    int32_t left = (int32_t)wvm_arg(vm, 1);
    int32_t top = (int32_t)wvm_arg(vm, 2);
    int32_t right = (int32_t)wvm_arg(vm, 3);
    int32_t bottom = (int32_t)wvm_arg(vm, 4);
    if (right <= left || bottom <= top || vm->host->gui_fill_rect == 0) {
        return 0u;
    }
    uint8_t color = gdi_color(vm->gui_text_color);
    vm->host->gui_fill_rect(vm->host->context, left, top,
                            (uint32_t)right - (uint32_t)left, 1u, color);
    vm->host->gui_fill_rect(vm->host->context, left, bottom - 1,
                            (uint32_t)right - (uint32_t)left, 1u, color);
    vm->host->gui_fill_rect(vm->host->context, left, top, 1u,
                            (uint32_t)bottom - (uint32_t)top, color);
    vm->host->gui_fill_rect(vm->host->context, right - 1, top, 1u,
                            (uint32_t)bottom - (uint32_t)top, color);
    return 1u;
}

static uint32_t api_GetClientRect(struct wvm *vm)
{
    uint32_t rect = wvm_arg(vm, 1);
    if (!gp(vm, rect, 16u)) {
        return 0u;
    }
    wvm_wr32(vm, rect, 0u);
    wvm_wr32(vm, rect + 4u, 0u);
    wvm_wr32(vm, rect + 8u, vm->gui_width);
    wvm_wr32(vm, rect + 12u, vm->gui_height);
    return 1u;
}

static uint32_t api_GetStockObject(struct wvm *vm)
{
    uint32_t object = wvm_arg(vm, 0);
    if (object == 0u || object == 4u || object == 5u) {
        if (vm->gui_brush_count == 16u) {
            return 0u;
        }
        uint32_t index = vm->gui_brush_count++;
        vm->gui_brush_colors[index] = object == 0u ? 0u
                                      : object == 4u ? 15u : 7u;
        return 0x30000u + index * 4u;
    }
    return 0u;
}

static uint32_t api_InvalidateRect(struct wvm *vm)
{
    (void)vm;
    return 1u;
}

static int read_wide_message(struct wvm *vm, uint32_t address, char *output,
                              uint32_t capacity)
{
    uint32_t source = 0u;
    uint32_t destination = 0u;
    while (destination + 1u < capacity) {
         uint32_t offset = source * 2u;
         if (address > UINT32_MAX - offset) {
             wvm_fail(vm, WINVM_ERR_MEMORY, address,
                      "stringa wide fora da memoria");
             return 0;
         }
         uint16_t value = wvm_rd16(vm, address + offset);
         if (vm->pending_status >= 0) {
             return 0;
         }
         ++source;
         if (value == 0u) {
             output[destination] = '\0';
             return 1;
         }
         if (value >= 0xd800u && value <= 0xdbffu) {
             offset = source * 2u;
             if (address > UINT32_MAX - offset) {
                 wvm_fail(vm, WINVM_ERR_MEMORY, address,
                          "stringa wide fora da memoria");
                 return 0;
             }
             uint16_t low = wvm_rd16(vm, address + offset);
             if (vm->pending_status >= 0) {
                 return 0;
             }
             if (low >= 0xdc00u && low <= 0xdfffu) {
                 ++source;
             }
             value = '?';
         } else if (value > 0x7fu) {
             value = '?';
         }
         output[destination++] = (char)value;
    }
    output[destination] = '\0';
    return 1;
}

static uint32_t message_box_show(struct wvm *vm, const char *title,
                                  const char *text)
{

    if (vm->host->gui_open != 0 && vm->host->gui_poll != 0 &&
        (vm->gui_window_open != 0u ||
         vm->host->gui_open(vm->host->context, "Message", 220u, 70u))) {
        if (vm->gui_window_open == 0u &&
            vm->host->gui_fill_rect != 0) {
            vm->host->gui_fill_rect(vm->host->context, 0, 0, 220u, 70u, 15u);
        }
        if (vm->host->gui_draw_text != 0) {
             vm->host->gui_draw_text(vm->host->context, 8, 8, title, 0u);
             vm->host->gui_draw_text(vm->host->context, 8, 24, text, 0u);
        }
        if (vm->host->gui_present != 0) {
            vm->host->gui_present(vm->host->context);
        }
        for (;;) {
            struct winvm_gui_event event;
            if (vm->host->gui_poll == 0 ||
                !vm->host->gui_poll(vm->host->context, &event)) {
                if (cancelled(vm)) {
                    return 0u;
                }
                if (vm->host->gui_wait != 0) {
                    vm->host->gui_wait(vm->host->context);
                }
                continue;
            }
            if (event.message == 0x0100u &&
                (event.wparam == '\r' || event.wparam == ' ')) {
                break;
            }
            if (event.message == 0x0010u) {
                break;
            }
        }
        if (vm->host->gui_close != 0) {
            if (vm->gui_window_open == 0u) {
                vm->host->gui_close(vm->host->context);
            }
        }
        return 1u;
    }
    out_text(vm, "[MessageBox] ");
    if (title[0] != '\0') {
        out_text(vm, title);
        out_text(vm, ": ");
    }
    out_text(vm, text);
    out_char(vm, '\n');
    return 1; /* IDOK */
}

static uint32_t api_MessageBoxA(struct wvm *vm)
{
    char text[256];
    char title[256];
    uint32_t text_address = wvm_arg(vm, 1);
    uint32_t title_address = wvm_arg(vm, 2);
    if (text_address == 0u) {
        text[0] = '\0';
    } else {
        (void)wvm_read_cstring(vm, text_address, text, sizeof(text));
    }
    if (title_address == 0u) {
        title[0] = '\0';
    } else {
        (void)wvm_read_cstring(vm, title_address, title, sizeof(title));
    }
    if (vm->pending_status >= 0) {
        return 0u;
    }
    return message_box_show(vm, title, text);
}

static uint32_t api_MessageBoxW(struct wvm *vm)
{
    char text[256];
    char title[256];
    uint32_t text_address = wvm_arg(vm, 1);
    uint32_t title_address = wvm_arg(vm, 2);
    if (text_address == 0u) {
        text[0] = '\0';
    } else if (!read_wide_message(vm, text_address, text, sizeof(text))) {
        return 0u;
    }
    if (title_address == 0u) {
        title[0] = '\0';
    } else if (!read_wide_message(vm, title_address, title, sizeof(title))) {
        return 0u;
    }
    if (vm->pending_status >= 0) {
        return 0u;
    }
    return message_box_show(vm, title, text);
}

static int multibyte_next(const uint8_t *input, uint32_t remaining,
                          int utf8, int strict, uint32_t *consumed,
                          uint32_t *codepoint)
{
    static const uint16_t cp1252_high[32] = {
        0x20acu, 0x0081u, 0x201au, 0x0192u, 0x201eu, 0x2026u, 0x2020u,
        0x2021u, 0x02c6u, 0x2030u, 0x0160u, 0x2039u, 0x0152u, 0x008du,
        0x017du, 0x008fu, 0x0090u, 0x2018u, 0x2019u, 0x201cu, 0x201du,
        0x2022u, 0x2013u, 0x2014u, 0x02dcu, 0x2122u, 0x0161u, 0x203au,
        0x0153u, 0x009du, 0x017eu, 0x0178u,
    };
    uint8_t first = input[0];
    if (!utf8) {
        *consumed = 1u;
        *codepoint = first >= 0x80u && first < 0xa0u
                         ? cp1252_high[first - 0x80u] : first;
        return 1;
    }

    uint32_t value;
    uint32_t count;
    uint32_t minimum;
    if (first < 0x80u) {
        *consumed = 1u;
        *codepoint = first;
        return 1;
    } else if (first >= 0xc2u && first <= 0xdfu) {
        value = first & 0x1fu;
        count = 2u;
        minimum = 0x80u;
    } else if (first >= 0xe0u && first <= 0xefu) {
        value = first & 0x0fu;
        count = 3u;
        minimum = 0x800u;
    } else if (first >= 0xf0u && first <= 0xf4u) {
        value = first & 0x07u;
        count = 4u;
        minimum = 0x10000u;
    } else {
        goto invalid;
    }
    if (remaining < count) {
        goto invalid;
    }
    for (uint32_t index = 1u; index < count; ++index) {
        if ((input[index] & 0xc0u) != 0x80u) {
            goto invalid;
        }
        value = (value << 6) | (input[index] & 0x3fu);
    }
    if (value < minimum || value > 0x10ffffu ||
        (value >= 0xd800u && value <= 0xdfffu)) {
        goto invalid;
    }
    *consumed = count;
    *codepoint = value;
    return 1;

invalid:
    if (strict) {
        return 0;
    }
    *consumed = 1u;
    *codepoint = 0xfffdu;
    return 1;
}

static uint32_t api_MultiByteToWideChar(struct wvm *vm)
{
    uint32_t code_page = wvm_arg(vm, 0);
    uint32_t flags = wvm_arg(vm, 1);
    uint32_t input_address = wvm_arg(vm, 2);
    int32_t input_length = (int32_t)wvm_arg(vm, 3);
    uint32_t output_address = wvm_arg(vm, 4);
    int32_t output_capacity = (int32_t)wvm_arg(vm, 5);
    int utf8 = code_page == 65001u;
    uint32_t input_size;
    uint32_t required = 0u;

    if ((code_page != 0u && code_page != 1252u && !utf8) ||
        (flags != 0u && (!utf8 || flags != 8u)) ||
        input_length == 0 || input_length < -1 ||
        output_capacity < 0 ||
        (output_address == 0u && output_capacity != 0)) {
        vm->last_error = 87u;
        return 0u;
    }
    if (input_length == -1) {
        input_size = guest_strlen(vm, input_address);
        if (vm->pending_status >= 0) {
            return 0u;
        }
        if (input_size >= 0x100000u) {
            vm->last_error = 87u;
            return 0u;
        }
        ++input_size;
    } else {
        input_size = (uint32_t)input_length;
        if (gp(vm, input_address, input_size) == 0) {
            return 0u;
        }
    }

    const uint8_t *input = vm->mem + input_address;
    for (uint32_t offset = 0u; offset < input_size;) {
        uint32_t consumed;
        uint32_t codepoint;
        if (!multibyte_next(input + offset, input_size - offset, utf8,
                            (flags & 8u) != 0u, &consumed, &codepoint)) {
            vm->last_error = 1113u;
            return 0u;
        }
        required += codepoint > 0xffffu ? 2u : 1u;
        offset += consumed;
    }
    if (output_address == 0u || output_capacity == 0) {
        return required;
    }
    if ((uint32_t)output_capacity < required) {
        vm->last_error = 122u;
        return 0u;
    }
    if (gp(vm, output_address, required * 2u) == 0) {
        return 0u;
    }

    uint32_t output_index = 0u;
    for (uint32_t offset = 0u; offset < input_size;) {
        uint32_t consumed;
        uint32_t codepoint;
        (void)multibyte_next(input + offset, input_size - offset, utf8, 0,
                             &consumed, &codepoint);
        if (codepoint > 0xffffu) {
            codepoint -= 0x10000u;
            wvm_wr16(vm, output_address + output_index++ * 2u,
                     (uint16_t)(0xd800u + (codepoint >> 10)));
            wvm_wr16(vm, output_address + output_index++ * 2u,
                     (uint16_t)(0xdc00u + (codepoint & 0x3ffu)));
        } else {
            wvm_wr16(vm, output_address + output_index++ * 2u,
                     (uint16_t)codepoint);
        }
        offset += consumed;
    }
    return required;
}

/* ---------------------------------------------------------------- tabela */

#define S(n, argc, fn) {n, argc, 0, fn}   /* stdcall */
#define C(n, fn) {n, 0, 1, fn}            /* cdecl */
#define CF(n, argc, fn) {n, argc, 1, fn}  /* cdecl with fixed arguments */

static const struct wvm_api api_table[] = {
    S("ExitProcess", 1, api_ExitProcess),
    S("TerminateProcess", 2, api_TerminateProcess),
    S("ExitThread", 1, api_ExitProcess),
    S("GetStdHandle", 1, api_GetStdHandle),
    S("WriteFile", 5, api_WriteFile),
    S("WriteConsoleA", 5, api_WriteFile),
    S("ReadFile", 5, api_ReadFile),
    S("ReadConsoleA", 5, api_ReadFile),
    S("SetConsoleTitleA", 1, api_Ok1),
    S("SetConsoleTextAttribute", 2, api_Ok1),
    S("SetConsoleMode", 2, api_Ok1),
    S("GetConsoleMode", 2, api_GetConsoleMode),
    S("FlushFileBuffers", 1, api_Ok1),
    S("CloseHandle", 1, api_Ok1),
    S("GetCommandLineA", 0, api_GetCommandLineA),
    S("GetModuleHandleA", 1, api_GetModuleHandleA),
    S("LoadLibraryA", 1, api_LoadLibraryA),
    S("GetProcAddress", 2, api_GetProcAddress),
    S("GetModuleFileNameA", 3, api_GetModuleFileNameA),
    S("GetStartupInfoA", 1, api_GetStartupInfoA),
    S("GetProcessHeap", 0, api_GetProcessHeap),
    S("HeapCreate", 3, api_HeapCreate),
    S("HeapAlloc", 3, api_HeapAlloc),
    S("HeapFree", 3, api_HeapFree),
    S("HeapReAlloc", 4, api_HeapReAlloc),
    S("HeapSize", 3, api_HeapSize),
    S("GlobalAlloc", 2, api_GlobalAlloc),
    S("GlobalFree", 1, api_GlobalFree),
    S("LocalAlloc", 2, api_GlobalAlloc),
    S("LocalFree", 1, api_GlobalFree),
    S("VirtualAlloc", 4, api_VirtualAlloc),
    S("VirtualFree", 3, api_VirtualFree),
    S("GetTickCount", 0, api_GetTickCount),
    S("Sleep", 1, api_Sleep),
    S("QueryPerformanceCounter", 1, api_QueryPerformanceCounter),
    S("QueryPerformanceFrequency", 1, api_QueryPerformanceFrequency),
    S("GetLastError", 0, api_GetLastError),
    S("SetLastError", 1, api_SetLastError),
    S("GetCurrentProcessId", 0, api_GetCurrentProcessId),
    S("GetCurrentThreadId", 0, api_GetCurrentThreadId),
    S("GetCurrentProcess", 0, api_GetCurrentProcess),
    S("IsDebuggerPresent", 0, api_Zero),
    S("SetUnhandledExceptionFilter", 1, api_Zero),
    S("GetACP", 0, api_GetACP),
    S("MultiByteToWideChar", 6, api_MultiByteToWideChar),
    S("GetVersion", 0, api_GetVersion),
    S("RegisterClassA", 1, api_RegisterClassA),
    S("RegisterClassExA", 1, api_RegisterClassExA),
    S("CreateWindowExA", 12, api_CreateWindowExA),
    S("CreateWindowA", 11, api_CreateWindowA),
    S("ShowWindow", 2, api_ShowWindow),
    S("UpdateWindow", 1, api_UpdateWindow),
    S("GetMessageA", 4, api_GetMessageA),
    S("PeekMessageA", 5, api_PeekMessageA),
    S("TranslateMessage", 1, api_TranslateMessage),
    S("DispatchMessageA", 1, api_DispatchMessageA),
    S("DefWindowProcA", 4, api_DefWindowProcA),
    S("PostQuitMessage", 1, api_PostQuitMessage),
    S("DestroyWindow", 1, api_DestroyWindow),
    S("GetDC", 1, api_GetDC),
    S("ReleaseDC", 2, api_ReleaseDC),
    S("AdjustWindowRect", 3, api_AdjustWindowRect),
    S("SetWindowTextA", 2, api_SetWindowTextA),
    S("StretchDIBits", 12, api_StretchDIBits),
    S("SwapBuffers", 1, api_SwapBuffers),
    S("BeginPaint", 2, api_BeginPaint),
    S("EndPaint", 2, api_EndPaint),
    S("FillRect", 3, api_FillRect),
    S("TextOutA", 5, api_TextOutA),
    S("SetTextColor", 2, api_SetTextColor),
    S("SetBkColor", 2, api_SetBkColor),
    S("CreateSolidBrush", 1, api_CreateSolidBrush),
    S("DeleteObject", 1, api_DeleteObject),
    S("Rectangle", 5, api_Rectangle),
    S("GetClientRect", 2, api_GetClientRect),
    S("GetStockObject", 1, api_GetStockObject),
    S("InvalidateRect", 3, api_InvalidateRect),
    S("GetEnvironmentVariableA", 3, api_Zero),
    S("InitializeCriticalSection", 1, api_Zero),
    S("EnterCriticalSection", 1, api_Zero),
    S("LeaveCriticalSection", 1, api_Zero),
    S("DeleteCriticalSection", 1, api_Zero),
    S("lstrlenA", 1, api_lstrlenA),
    S("lstrcpyA", 2, api_strcpy),
    S("lstrcatA", 2, api_strcat),
    S("lstrcmpA", 2, api_strcmp),
    S("lstrcmpiA", 2, api_stricmp),
    S("MessageBoxA", 4, api_MessageBoxA),
    S("MessageBoxW", 4, api_MessageBoxW),
    C("wsprintfA", api_sprintf),
    C("printf", api_printf),
    C("sprintf", api_sprintf),
    CF("_vsnprintf", 4, api_vsnprintf),
    CF("vsnprintf", 4, api_vsnprintf),
    C("puts", api_puts),
    C("putchar", api_putchar),
    C("getchar", api_getchar),
    C("fputc", api_fputc),
    C("_fputc", api_fputc),
    C("malloc", api_malloc),
    C("_strdup", api_strdup),
    C("strdup", api_strdup),
    C("mkdir", api_mkdir),
    C("_mkdir", api_mkdir),
    CF("__set_app_type", 1, api_Zero),
    C("__p__fmode", api_CrtFmode),
    C("__p__commode", api_CrtCommode),
    CF("__getmainargs", 5, api_GetMainArgs),
    CF("_initterm", 2, api_initterm),
    C("_onexit", api_OnExit),
    CF("_lock", 1, api_Zero),
    CF("_unlock", 1, api_Zero),
    C("_errno", api_CrtErrno),
    C("calloc", api_calloc),
    C("realloc", api_realloc),
    C("free", api_free),
    CF("fopen", 2, api_fopen),
    CF("_fopen", 2, api_fopen),
    CF("fread", 4, api_fread),
    CF("_fread", 4, api_fread),
    CF("fseek", 3, api_fseek),
    CF("_fseek", 3, api_fseek),
    CF("ftell", 1, api_ftell),
    CF("_ftell", 1, api_ftell),
    CF("fclose", 1, api_fclose),
    CF("_fclose", 1, api_fclose),
    CF("fflush", 1, api_fflush),
    CF("_fflush", 1, api_fflush),
    CF("feof", 1, api_feof),
    CF("ferror", 1, api_ferror),
    C("strlen", api_lstrlenA),
    CF("_strnlen", 2, api_strnlen),
    CF("strnlen", 2, api_strnlen),
    C("strcpy", api_strcpy),
    C("strncpy", api_strncpy),
    C("strcat", api_strcat),
    C("strcmp", api_strcmp),
    C("_stricmp", api_stricmp),
    CF("_strnicmp", 3, api_strnicmp),
    CF("strnicmp", 3, api_strnicmp),
    C("strncmp", api_strncmp),
    C("tolower", api_tolower),
    C("_tolower", api_tolower),
    C("toupper", api_toupper),
    C("_toupper", api_toupper),
    C("strchr", api_strchr),
    C("memcpy", api_memcpy),
    C("memmove", api_memcpy),
    C("memset", api_memset),
    C("memcmp", api_memcmp),
    C("atoi", api_atoi),
    C("abs", api_abs),
    C("rand", api_rand),
    C("srand", api_srand),
    C("exit", api_exit),
    C("_exit", api_exit),
};

const struct wvm_api *wvm_api_find(const char *name)
{
    uint32_t i;

    for (i = 0; i < sizeof(api_table) / sizeof(api_table[0]); i++) {
        const char *a = api_table[i].name, *b = name;

        while (*a && *a == *b) {
            a++;
            b++;
        }
        if (*a == 0 && *b == 0) {
            return &api_table[i];
        }
    }
    return 0;
}

void wvm_api_dispatch(struct wvm *vm, uint32_t index)
{
    const struct wvm_thunk *t;
    uint32_t ret, result;

    if (index == WVM_MAX_THUNKS && vm->crt_init_active != 0u) {
        (void)crt_init_schedule_next(vm);
        return;
    }
    if (index == WVM_MAX_THUNKS && vm->gui_callback_active != 0u) {
        vm->r[ESP] = vm->gui_callback_esp + 8u;
        vm->eip = vm->gui_callback_return;
        vm->gui_callback_active = 0u;
        return;
    }
    if (index == 0u) {
        /* Thunk zero is reserved by the PE loader as entrypoint return. */
        vm->exit_code = vm->r[EAX];
        vm->running = 0;
        return;
    }
    if (index >= vm->thunk_count) {
        wvm_fail(vm, WINVM_ERR_OPCODE, vm->eip, "salto para thunk invalido");
        return;
    }
    t = &vm->thunks[index];
    if (!t->api) {
        wvm_fail(vm, WINVM_ERR_API, vm->eip, t->name);
        return;
    }
    ret = wvm_rd32(vm, vm->r[ESP]);
    result = t->api->function(vm);
    if (vm->gui_api_transfer != 0u) {
        vm->gui_api_transfer = 0u;
        return;
    }
    if (vm->pending_status >= 0) {
        return;
    }
    vm->r[EAX] = result;
    vm->r[ESP] += 4u + (t->api->cdecl_call ? 0u : 4u * t->api->arg_words);
    vm->eip = ret;
}