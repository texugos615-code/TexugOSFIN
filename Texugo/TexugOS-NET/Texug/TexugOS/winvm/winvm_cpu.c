/* Interpretador x86 de 32 bits (subconjunto inteiro) do WinVM. */
#include "winvm_internal.h"

/* ---------------------------------------------------------------- memoria */

void wvm_fail(struct wvm *vm, enum winvm_status status, uint32_t address,
              const char *message)
{
    if (vm->pending_status >= 0) {
        return; /* mantem a primeira falha */
    }
    vm->pending_status = (int)status;
    vm->fault_address = address;
    if (message) {
        uint32_t i = 0;
        while (message[i] && i + 1 < sizeof(vm->message)) {
            vm->message[i] = message[i];
            i++;
        }
        vm->message[i] = 0;
    }
}

int wvm_range_ok(const struct wvm *vm, uint32_t address, uint32_t length)
{
    if (address < WVM_NULL_GUARD) {
        return 0;
    }
    if (address > vm->mem_size || length > vm->mem_size - address) {
        return 0;
    }
    return 1;
}

static int check(struct wvm *vm, uint32_t address, uint32_t length)
{
    if (!wvm_range_ok(vm, address, length)) {
        wvm_fail(vm, WINVM_ERR_MEMORY, address,
                 "acesso a memoria invalida");
        return 0;
    }
    return 1;
}

uint8_t wvm_rd8(struct wvm *vm, uint32_t a)
{
    return check(vm, a, 1) ? vm->mem[a] : 0;
}

uint16_t wvm_rd16(struct wvm *vm, uint32_t a)
{
    if (!check(vm, a, 2)) {
        return 0;
    }
    return (uint16_t)(vm->mem[a] | (vm->mem[a + 1] << 8));
}

uint32_t wvm_rd32(struct wvm *vm, uint32_t a)
{
    if (!check(vm, a, 4)) {
        return 0;
    }
    return (uint32_t)vm->mem[a] | ((uint32_t)vm->mem[a + 1] << 8) |
           ((uint32_t)vm->mem[a + 2] << 16) | ((uint32_t)vm->mem[a + 3] << 24);
}

void wvm_wr8(struct wvm *vm, uint32_t a, uint8_t v)
{
    if (check(vm, a, 1)) {
        vm->mem[a] = v;
    }
}

void wvm_wr16(struct wvm *vm, uint32_t a, uint16_t v)
{
    if (check(vm, a, 2)) {
        vm->mem[a] = (uint8_t)v;
        vm->mem[a + 1] = (uint8_t)(v >> 8);
    }
}

void wvm_wr32(struct wvm *vm, uint32_t a, uint32_t v)
{
    if (check(vm, a, 4)) {
        vm->mem[a] = (uint8_t)v;
        vm->mem[a + 1] = (uint8_t)(v >> 8);
        vm->mem[a + 2] = (uint8_t)(v >> 16);
        vm->mem[a + 3] = (uint8_t)(v >> 24);
    }
}

static uint32_t rd(struct wvm *vm, uint32_t a, int size)
{
    return size == 1 ? wvm_rd8(vm, a) : size == 2 ? wvm_rd16(vm, a)
                                                  : wvm_rd32(vm, a);
}

static void wr(struct wvm *vm, uint32_t a, int size, uint32_t v)
{
    if (size == 1) {
        wvm_wr8(vm, a, (uint8_t)v);
    } else if (size == 2) {
        wvm_wr16(vm, a, (uint16_t)v);
    } else {
        wvm_wr32(vm, a, v);
    }
}

/* ---------------------------------------------------------------- registros */

static uint32_t reg_read(struct wvm *vm, int index, int size)
{
    if (size == 1) {
        return index < 4 ? (vm->r[index] & 0xFFu)
                         : ((vm->r[index - 4] >> 8) & 0xFFu);
    }
    if (size == 2) {
        return vm->r[index] & 0xFFFFu;
    }
    return vm->r[index];
}

static void reg_write(struct wvm *vm, int index, int size, uint32_t value)
{
    if (size == 1) {
        if (index < 4) {
            vm->r[index] = (vm->r[index] & ~0xFFu) | (value & 0xFFu);
        } else {
            vm->r[index - 4] =
                (vm->r[index - 4] & ~0xFF00u) | ((value & 0xFFu) << 8);
        }
    } else if (size == 2) {
        vm->r[index] = (vm->r[index] & ~0xFFFFu) | (value & 0xFFFFu);
    } else {
        vm->r[index] = value;
    }
}

static uint32_t size_mask(int size)
{
    return size == 1 ? 0xFFu : size == 2 ? 0xFFFFu : 0xFFFFFFFFu;
}

static uint32_t size_sign(int size)
{
    return size == 1 ? 0x80u : size == 2 ? 0x8000u : 0x80000000u;
}

static int32_t sign_extend(uint32_t v, int size)
{
    if (size == 1) {
        return (int8_t)v;
    }
    if (size == 2) {
        return (int16_t)v;
    }
    return (int32_t)v;
}

/* ---------------------------------------------------------------- busca */

static uint8_t fetch8(struct wvm *vm)
{
    uint8_t v = wvm_rd8(vm, vm->eip);
    vm->eip++;
    return v;
}

static uint16_t fetch16(struct wvm *vm)
{
    uint16_t v = wvm_rd16(vm, vm->eip);
    vm->eip += 2;
    return v;
}

static uint32_t fetch32(struct wvm *vm)
{
    uint32_t v = wvm_rd32(vm, vm->eip);
    vm->eip += 4;
    return v;
}

static uint32_t fetch_imm(struct wvm *vm, int size)
{
    return size == 1 ? fetch8(vm) : size == 2 ? fetch16(vm) : fetch32(vm);
}

/* ---------------------------------------------------------------- pilha */

static void push(struct wvm *vm, uint32_t value, int size)
{
    vm->r[ESP] -= (uint32_t)size;
    wr(vm, vm->r[ESP], size, value);
}

static uint32_t pop(struct wvm *vm, int size)
{
    uint32_t v = rd(vm, vm->r[ESP], size);
    vm->r[ESP] += (uint32_t)size;
    return v;
}

/* ---------------------------------------------------------------- flags */

static void set_flag(struct wvm *vm, uint32_t flag, int on)
{
    if (on) {
        vm->eflags |= flag;
    } else {
        vm->eflags &= ~flag;
    }
}

static int parity(uint32_t v)
{
    v &= 0xFFu;
    v ^= v >> 4;
    v ^= v >> 2;
    v ^= v >> 1;
    return (~v) & 1u;
}

static void set_szp(struct wvm *vm, uint32_t result, int size)
{
    result &= size_mask(size);
    set_flag(vm, FL_ZF, result == 0);
    set_flag(vm, FL_SF, (result & size_sign(size)) != 0);
    set_flag(vm, FL_PF, parity(result));
}

static int condition(const struct wvm *vm, unsigned cc)
{
    uint32_t f = vm->eflags;
    int cf = (f & FL_CF) != 0, zf = (f & FL_ZF) != 0, sf = (f & FL_SF) != 0;
    int of = (f & FL_OF) != 0, pf = (f & FL_PF) != 0;
    int result;

    switch (cc >> 1) {
    case 0: result = of; break;
    case 1: result = cf; break;
    case 2: result = zf; break;
    case 3: result = cf || zf; break;
    case 4: result = sf; break;
    case 5: result = pf; break;
    case 6: result = sf != of; break;
    default: result = zf || (sf != of); break;
    }
    return (cc & 1u) ? !result : result;
}

/* ALU: 0 add, 1 or, 2 adc, 3 sbb, 4 and, 5 sub, 6 xor, 7 cmp */
static uint32_t alu(struct wvm *vm, int op, uint32_t a, uint32_t b, int size)
{
    uint32_t mask = size_mask(size), sign = size_sign(size);
    uint32_t carry = (vm->eflags & FL_CF) ? 1u : 0u;
    uint64_t wide;
    uint32_t r;

    a &= mask;
    b &= mask;
    switch (op) {
    case 0:
    case 2:
        if (op == 0) {
            carry = 0;
        }
        wide = (uint64_t)a + b + carry;
        r = (uint32_t)wide & mask;
        set_flag(vm, FL_CF, wide > mask);
        set_flag(vm, FL_OF, ((a ^ r) & (b ^ r) & sign) != 0);
        set_flag(vm, FL_AF, ((a ^ b ^ r) & 0x10u) != 0);
        break;
    case 3:
    case 5:
    case 7:
        if (op != 3) {
            carry = 0;
        }
        wide = (uint64_t)b + carry;
        r = (a - b - carry) & mask;
        set_flag(vm, FL_CF, (uint64_t)a < wide);
        set_flag(vm, FL_OF, ((a ^ b) & (a ^ r) & sign) != 0);
        set_flag(vm, FL_AF, ((a ^ b ^ r) & 0x10u) != 0);
        break;
    default:
        r = (op == 1 ? (a | b) : op == 4 ? (a & b) : (a ^ b)) & mask;
        set_flag(vm, FL_CF, 0);
        set_flag(vm, FL_OF, 0);
        set_flag(vm, FL_AF, 0);
        break;
    }
    set_szp(vm, r, size);
    return r;
}

static uint32_t incdec(struct wvm *vm, uint32_t a, int size, int decrement)
{
    uint32_t keep = vm->eflags & FL_CF;
    uint32_t r = alu(vm, decrement ? 5 : 0, a, 1, size);

    vm->eflags = (vm->eflags & ~FL_CF) | keep;
    return r;
}

/* ---------------------------------------------------------------- modrm */

struct modrm {
    uint8_t mod, reg, rm;
    uint32_t address;
};

static void modrm_decode(struct wvm *vm, struct modrm *m, uint32_t seg_base)
{
    uint8_t b = fetch8(vm);
    uint32_t address = 0;

    m->mod = b >> 6;
    m->reg = (b >> 3) & 7u;
    m->rm = b & 7u;
    if (m->mod == 3) {
        m->address = 0;
        return;
    }
    if (m->rm == 4) {
        uint8_t sib = fetch8(vm);
        uint8_t scale = sib >> 6, index = (sib >> 3) & 7u, base = sib & 7u;

        if (base == 5 && m->mod == 0) {
            address = fetch32(vm);
        } else {
            address = vm->r[base];
        }
        if (index != 4) {
            address += vm->r[index] << scale;
        }
    } else if (m->rm == 5 && m->mod == 0) {
        address = fetch32(vm);
    } else {
        address = vm->r[m->rm];
    }
    if (m->mod == 1) {
        address += (uint32_t)(int32_t)(int8_t)fetch8(vm);
    } else if (m->mod == 2) {
        address += fetch32(vm);
    }
    m->address = address + seg_base;
}

static uint32_t rm_read(struct wvm *vm, const struct modrm *m, int size)
{
    return m->mod == 3 ? reg_read(vm, m->rm, size)
                       : rd(vm, m->address, size);
}

static void rm_write(struct wvm *vm, const struct modrm *m, int size,
                     uint32_t value)
{
    if (m->mod == 3) {
        reg_write(vm, m->rm, size, value);
    } else {
        wr(vm, m->address, size, value);
    }
}

/* ---------------------------------------------------------------- shifts */

static uint32_t shift_op(struct wvm *vm, int op, uint32_t a, uint32_t count,
                         int size)
{
    uint32_t mask = size_mask(size), sign = size_sign(size);
    uint32_t bits = (uint32_t)size * 8u;
    uint32_t r = a & mask;
    int cf;

    count &= 31u;
    if (count == 0) {
        return r;
    }
    switch (op) {
    case 0: /* rol */
        count %= bits;
        if (count) {
            r = ((r << count) | (r >> (bits - count))) & mask;
        }
        set_flag(vm, FL_CF, r & 1u);
        set_flag(vm, FL_OF, ((r & sign) != 0) != ((r & 1u) != 0));
        return r;
    case 1: /* ror */
        count %= bits;
        if (count) {
            r = ((r >> count) | (r << (bits - count))) & mask;
        }
        set_flag(vm, FL_CF, (r & sign) != 0);
        set_flag(vm, FL_OF, ((r & sign) != 0) != ((r & (sign >> 1)) != 0));
        return r;
    case 4:
    case 6: /* shl / sal */
        cf = count <= bits ? (int)((r >> (bits - count)) & 1u) : 0;
        r = count >= bits ? 0 : (r << count) & mask;
        set_flag(vm, FL_CF, cf);
        set_flag(vm, FL_OF, ((r & sign) != 0) != cf);
        break;
    case 5: /* shr */
        cf = count <= bits ? (int)((r >> (count - 1)) & 1u) : 0;
        set_flag(vm, FL_OF, (a & sign) != 0);
        r = count >= bits ? 0 : r >> count;
        set_flag(vm, FL_CF, cf);
        break;
    case 7: { /* sar */
        int32_t s = sign_extend(r, size);

        cf = (int)(((uint32_t)s >> (count >= bits ? bits - 1 : count - 1)) & 1u);
        r = (uint32_t)(s >> (count >= bits ? bits - 1 : count)) & mask;
        set_flag(vm, FL_CF, cf);
        set_flag(vm, FL_OF, 0);
        break;
    }
    default:
        wvm_fail(vm, WINVM_ERR_OPCODE, vm->insn_eip,
                 "rotacao com carry (rcl/rcr) nao suportada");
        return r;
    }
    set_szp(vm, r, size);
    return r;
}

/* ---------------------------------------------------------------- grupo 3 */

static void group3(struct wvm *vm, int size, uint32_t seg)
{
    struct modrm m;
    uint32_t v, mask = size_mask(size);

    modrm_decode(vm, &m, seg);
    v = rm_read(vm, &m, size);
    switch (m.reg) {
    case 0:
    case 1: {
        uint32_t imm = fetch_imm(vm, size);

        alu(vm, 4, v, imm, size);
        break;
    }
    case 2:
        rm_write(vm, &m, size, ~v & mask);
        break;
    case 3: {
        uint32_t r = alu(vm, 5, 0, v, size);

        set_flag(vm, FL_CF, (v & mask) != 0);
        rm_write(vm, &m, size, r);
        break;
    }
    case 4: { /* mul */
        uint64_t p;

        if (size == 1) {
            p = (uint64_t)(vm->r[EAX] & 0xFFu) * (v & 0xFFu);
            reg_write(vm, EAX, 2, (uint32_t)p);
            set_flag(vm, FL_CF, (p >> 8) != 0);
        } else if (size == 2) {
            p = (uint64_t)(vm->r[EAX] & 0xFFFFu) * (v & 0xFFFFu);
            reg_write(vm, EAX, 2, (uint32_t)p);
            reg_write(vm, EDX, 2, (uint32_t)(p >> 16));
            set_flag(vm, FL_CF, (p >> 16) != 0);
        } else {
            p = (uint64_t)vm->r[EAX] * v;
            vm->r[EAX] = (uint32_t)p;
            vm->r[EDX] = (uint32_t)(p >> 32);
            set_flag(vm, FL_CF, (p >> 32) != 0);
        }
        set_flag(vm, FL_OF, (vm->eflags & FL_CF) != 0);
        break;
    }
    case 5: { /* imul */
        int64_t p;

        if (size == 1) {
            p = (int64_t)(int8_t)vm->r[EAX] * (int8_t)v;
            reg_write(vm, EAX, 2, (uint32_t)p);
            set_flag(vm, FL_CF, p != (int8_t)p);
        } else if (size == 2) {
            p = (int64_t)(int16_t)vm->r[EAX] * (int16_t)v;
            reg_write(vm, EAX, 2, (uint32_t)p);
            reg_write(vm, EDX, 2, (uint32_t)((uint64_t)p >> 16));
            set_flag(vm, FL_CF, p != (int16_t)p);
        } else {
            p = (int64_t)(int32_t)vm->r[EAX] * (int32_t)v;
            vm->r[EAX] = (uint32_t)p;
            vm->r[EDX] = (uint32_t)((uint64_t)p >> 32);
            set_flag(vm, FL_CF, p != (int32_t)p);
        }
        set_flag(vm, FL_OF, (vm->eflags & FL_CF) != 0);
        break;
    }
    default: { /* 6 div, 7 idiv */
        int is_signed = m.reg == 7;

        if ((v & mask) == 0) {
            wvm_fail(vm, WINVM_ERR_DIVIDE, vm->insn_eip, "divisao por zero");
            break;
        }
        if (size == 4) {
            uint64_t n = ((uint64_t)vm->r[EDX] << 32) | vm->r[EAX];
            uint64_t d = v, q, rem;
            int neg_n = 0, neg_d = 0;

            if (is_signed) {
                neg_n = (vm->r[EDX] & 0x80000000u) != 0;
                neg_d = (v & 0x80000000u) != 0;
                if (neg_n) {
                    n = (uint64_t)0 - n;
                }
                if (neg_d) {
                    d = (uint64_t)(uint32_t)(0u - v);
                }
            }
            /* sem libgcc no kernel: divisao de 64 bits propria */
            q = wvm_udiv64(n, d, &rem);
            if (is_signed) {
                int neg_q = neg_n != neg_d;

                if (q > (neg_q ? 0x80000000u : 0x7FFFFFFFu)) {
                    wvm_fail(vm, WINVM_ERR_DIVIDE, vm->insn_eip,
                             "estouro na divisao");
                    break;
                }
                vm->r[EAX] = neg_q ? 0u - (uint32_t)q : (uint32_t)q;
                vm->r[EDX] = neg_n ? 0u - (uint32_t)rem : (uint32_t)rem;
            } else {
                if (q >> 32) {
                    wvm_fail(vm, WINVM_ERR_DIVIDE, vm->insn_eip,
                             "estouro na divisao");
                    break;
                }
                vm->r[EAX] = (uint32_t)q;
                vm->r[EDX] = (uint32_t)rem;
            }
        } else if (size == 2) {
            uint32_t n = ((vm->r[EDX] & 0xFFFFu) << 16) | (vm->r[EAX] & 0xFFFFu);

            if (is_signed) {
                int32_t sn = (int32_t)n, sd = (int16_t)v;
                int32_t q = sn / sd;

                if (q != (int16_t)q) {
                    wvm_fail(vm, WINVM_ERR_DIVIDE, vm->insn_eip,
                             "estouro na divisao");
                    break;
                }
                reg_write(vm, EAX, 2, (uint32_t)q);
                reg_write(vm, EDX, 2, (uint32_t)(sn % sd));
            } else {
                uint32_t q = n / (v & 0xFFFFu);

                if (q > 0xFFFFu) {
                    wvm_fail(vm, WINVM_ERR_DIVIDE, vm->insn_eip,
                             "estouro na divisao");
                    break;
                }
                reg_write(vm, EAX, 2, q);
                reg_write(vm, EDX, 2, n % (v & 0xFFFFu));
            }
        } else {
            uint32_t n = vm->r[EAX] & 0xFFFFu;

            if (is_signed) {
                int32_t sn = (int16_t)n, sd = (int8_t)v;
                int32_t q = sn / sd;

                if (q != (int8_t)q) {
                    wvm_fail(vm, WINVM_ERR_DIVIDE, vm->insn_eip,
                             "estouro na divisao");
                    break;
                }
                reg_write(vm, EAX, 2, ((uint32_t)(sn % sd) << 8) | ((uint32_t)q & 0xFFu));
            } else {
                uint32_t q = n / (v & 0xFFu);

                if (q > 0xFFu) {
                    wvm_fail(vm, WINVM_ERR_DIVIDE, vm->insn_eip,
                             "estouro na divisao");
                    break;
                }
                reg_write(vm, EAX, 2, ((n % (v & 0xFFu)) << 8) | q);
            }
        }
        break;
    }
    }
}

/* ---------------------------------------------------------------- strings */

static void string_op(struct wvm *vm, uint8_t op, int size, int rep)
{
    int delta = (vm->eflags & FL_DF) ? -size : size;
    int compares = op == 0xA6 || op == 0xA7 || op == 0xAE || op == 0xAF;

    for (;;) {
        uint32_t a, b;

        if (rep && vm->r[ECX] == 0) {
            return;
        }
        switch (op) {
        case 0xA4: case 0xA5:
            wr(vm, vm->r[EDI], size, rd(vm, vm->r[ESI], size));
            vm->r[ESI] += (uint32_t)delta;
            vm->r[EDI] += (uint32_t)delta;
            break;
        case 0xAA: case 0xAB:
            wr(vm, vm->r[EDI], size, reg_read(vm, EAX, size));
            vm->r[EDI] += (uint32_t)delta;
            break;
        case 0xAC: case 0xAD:
            reg_write(vm, EAX, size, rd(vm, vm->r[ESI], size));
            vm->r[ESI] += (uint32_t)delta;
            break;
        case 0xA6: case 0xA7:
            a = rd(vm, vm->r[ESI], size);
            b = rd(vm, vm->r[EDI], size);
            alu(vm, 7, a, b, size);
            vm->r[ESI] += (uint32_t)delta;
            vm->r[EDI] += (uint32_t)delta;
            break;
        default: /* 0xAE, 0xAF scas */
            a = reg_read(vm, EAX, size);
            b = rd(vm, vm->r[EDI], size);
            alu(vm, 7, a, b, size);
            vm->r[EDI] += (uint32_t)delta;
            break;
        }
        if (vm->pending_status >= 0) {
            return;
        }
        if (!rep) {
            return;
        }
        vm->r[ECX]--;
        if (compares) {
            int zf = (vm->eflags & FL_ZF) != 0;

            /* repe (F3) para quando diferente; repne (F2) quando igual */
            if ((rep == 1 && !zf) || (rep == 2 && zf)) {
                return;
            }
        }
    }
}

/* ---------------------------------------------------------------- reset */

void wvm_cpu_reset(struct wvm *vm, uint32_t entry, uint32_t stack_top)
{
    int i;

    for (i = 0; i < 8; i++) {
        vm->r[i] = 0;
    }
    vm->r[ESP] = stack_top;
    vm->eip = entry;
    vm->eflags = 0x202u;
}

/* ---------------------------------------------------------------- passo */

void wvm_cpu_step(struct wvm *vm)
{
    uint32_t seg = 0;
    int opsize = 4, rep = 0;
    uint8_t op;
    struct modrm m;

    vm->insn_eip = vm->eip;
    vm->insn_count++;

    for (;;) {
        op = fetch8(vm);
        if (op == 0x66) {
            opsize = 2;
        } else if (op == 0xF3) {
            rep = 1;
        } else if (op == 0xF2) {
            rep = 2;
        } else if (op == 0xF0) {
            /* A VM executa um unico fluxo guest; nao ha concorrencia para
             * que o prefixo LOCK precise serializar alem desta instrucao. */
        } else if (op == 0x64) {
            seg = vm->fs_base;
        } else if (op == 0x2E || op == 0x36 || op == 0x3E || op == 0x26 ||
                   op == 0x65) {
            /* segmentos planos: ignorados (gs nao e modelado) */
        } else {
            break;
        }
        if (vm->pending_status >= 0) {
            return;
        }
    }

    switch (op) {
    /* ALU classica: 00-3F */
    case 0x00: case 0x08: case 0x10: case 0x18: case 0x20: case 0x28:
    case 0x30: case 0x38: { /* Eb,Gb */
        int o = op >> 3;
        uint32_t r;

        modrm_decode(vm, &m, seg);
        r = alu(vm, o, rm_read(vm, &m, 1), reg_read(vm, m.reg, 1), 1);
        if (o != 7) {
            rm_write(vm, &m, 1, r);
        }
        break;
    }
    case 0x01: case 0x09: case 0x11: case 0x19: case 0x21: case 0x29:
    case 0x31: case 0x39: { /* Ev,Gv */
        int o = op >> 3;
        uint32_t r;

        modrm_decode(vm, &m, seg);
        r = alu(vm, o, rm_read(vm, &m, opsize), reg_read(vm, m.reg, opsize),
                opsize);
        if (o != 7) {
            rm_write(vm, &m, opsize, r);
        }
        break;
    }
    case 0x02: case 0x0A: case 0x12: case 0x1A: case 0x22: case 0x2A:
    case 0x32: case 0x3A: { /* Gb,Eb */
        int o = op >> 3;
        uint32_t r;

        modrm_decode(vm, &m, seg);
        r = alu(vm, o, reg_read(vm, m.reg, 1), rm_read(vm, &m, 1), 1);
        if (o != 7) {
            reg_write(vm, m.reg, 1, r);
        }
        break;
    }
    case 0x03: case 0x0B: case 0x13: case 0x1B: case 0x23: case 0x2B:
    case 0x33: case 0x3B: { /* Gv,Ev */
        int o = op >> 3;
        uint32_t r;

        modrm_decode(vm, &m, seg);
        r = alu(vm, o, reg_read(vm, m.reg, opsize), rm_read(vm, &m, opsize),
                opsize);
        if (o != 7) {
            reg_write(vm, m.reg, opsize, r);
        }
        break;
    }
    case 0x04: case 0x0C: case 0x14: case 0x1C: case 0x24: case 0x2C:
    case 0x34: case 0x3C: { /* AL,Ib */
        int o = op >> 3;
        uint32_t r = alu(vm, o, reg_read(vm, EAX, 1), fetch8(vm), 1);

        if (o != 7) {
            reg_write(vm, EAX, 1, r);
        }
        break;
    }
    case 0x05: case 0x0D: case 0x15: case 0x1D: case 0x25: case 0x2D:
    case 0x35: case 0x3D: { /* eAX,Iz */
        int o = op >> 3;
        uint32_t r = alu(vm, o, reg_read(vm, EAX, opsize),
                         fetch_imm(vm, opsize), opsize);

        if (o != 7) {
            reg_write(vm, EAX, opsize, r);
        }
        break;
    }

    case 0x40: case 0x41: case 0x42: case 0x43:
    case 0x44: case 0x45: case 0x46: case 0x47:
        reg_write(vm, op & 7, opsize,
                  incdec(vm, reg_read(vm, op & 7, opsize), opsize, 0));
        break;
    case 0x48: case 0x49: case 0x4A: case 0x4B:
    case 0x4C: case 0x4D: case 0x4E: case 0x4F:
        reg_write(vm, op & 7, opsize,
                  incdec(vm, reg_read(vm, op & 7, opsize), opsize, 1));
        break;

    case 0x50: case 0x51: case 0x52: case 0x53:
    case 0x54: case 0x55: case 0x56: case 0x57:
        push(vm, reg_read(vm, op & 7, opsize), opsize);
        break;
    case 0x58: case 0x59: case 0x5A: case 0x5B:
    case 0x5C: case 0x5D: case 0x5E: case 0x5F: {
        uint32_t v = pop(vm, opsize);

        reg_write(vm, op & 7, opsize, v);
        break;
    }
    case 0x60: { /* pushad */
        uint32_t sp = vm->r[ESP];
        int i;

        for (i = 0; i < 8; i++) {
            push(vm, i == ESP ? sp : vm->r[i], 4);
        }
        break;
    }
    case 0x61: { /* popad */
        int i;

        for (i = 7; i >= 0; i--) {
            uint32_t v = pop(vm, 4);

            if (i != ESP) {
                vm->r[i] = v;
            }
        }
        break;
    }
    case 0x68:
        push(vm, fetch_imm(vm, opsize), opsize);
        break;
    case 0x6A:
        push(vm, (uint32_t)(int32_t)(int8_t)fetch8(vm), opsize);
        break;
    case 0x69: case 0x6B: { /* imul Gv,Ev,imm */
        int64_t p;
        int32_t imm;

        modrm_decode(vm, &m, seg);
        imm = op == 0x6B ? (int8_t)fetch8(vm)
                         : sign_extend(fetch_imm(vm, opsize), opsize);
        p = (int64_t)sign_extend(rm_read(vm, &m, opsize), opsize) * imm;
        reg_write(vm, m.reg, opsize, (uint32_t)p);
        set_flag(vm, FL_CF, p != sign_extend((uint32_t)p, opsize));
        set_flag(vm, FL_OF, (vm->eflags & FL_CF) != 0);
        break;
    }

    case 0x70: case 0x71: case 0x72: case 0x73:
    case 0x74: case 0x75: case 0x76: case 0x77:
    case 0x78: case 0x79: case 0x7A: case 0x7B:
    case 0x7C: case 0x7D: case 0x7E: case 0x7F: {
        int32_t rel = (int8_t)fetch8(vm);

        if (condition(vm, op & 15u)) {
            vm->eip += (uint32_t)rel;
        }
        break;
    }

    case 0x80: case 0x82: case 0x81: case 0x83: {
        int size = (op == 0x81 || op == 0x83) ? opsize : 1;
        uint32_t imm, r;

        modrm_decode(vm, &m, seg);
        imm = op == 0x83 ? (uint32_t)(int32_t)(int8_t)fetch8(vm)
                         : fetch_imm(vm, size);
        r = alu(vm, m.reg, rm_read(vm, &m, size), imm, size);
        if (m.reg != 7) {
            rm_write(vm, &m, size, r);
        }
        break;
    }
    case 0x84: case 0x85: {
        int size = op == 0x84 ? 1 : opsize;

        modrm_decode(vm, &m, seg);
        alu(vm, 4, rm_read(vm, &m, size), reg_read(vm, m.reg, size), size);
        break;
    }
    case 0x86: case 0x87: {
        int size = op == 0x86 ? 1 : opsize;
        uint32_t a, b;

        modrm_decode(vm, &m, seg);
        a = rm_read(vm, &m, size);
        b = reg_read(vm, m.reg, size);
        rm_write(vm, &m, size, b);
        reg_write(vm, m.reg, size, a);
        break;
    }
    case 0x88: case 0x89:
        modrm_decode(vm, &m, seg);
        rm_write(vm, &m, op == 0x88 ? 1 : opsize,
                 reg_read(vm, m.reg, op == 0x88 ? 1 : opsize));
        break;
    case 0x8A: case 0x8B:
        modrm_decode(vm, &m, seg);
        reg_write(vm, m.reg, op == 0x8A ? 1 : opsize,
                  rm_read(vm, &m, op == 0x8A ? 1 : opsize));
        break;
    case 0x8D: /* lea */
        modrm_decode(vm, &m, 0);
        if (m.mod == 3) {
            wvm_fail(vm, WINVM_ERR_OPCODE, vm->insn_eip, "lea invalido");
        } else {
            reg_write(vm, m.reg, opsize, m.address);
        }
        break;
    case 0x8F: { /* pop Ev */
        uint32_t v = pop(vm, opsize);

        modrm_decode(vm, &m, seg);
        rm_write(vm, &m, opsize, v);
        break;
    }
    case 0x90:
        break;
    case 0x91: case 0x92: case 0x93: case 0x94:
    case 0x95: case 0x96: case 0x97: {
        uint32_t a = reg_read(vm, EAX, opsize);

        reg_write(vm, EAX, opsize, reg_read(vm, op & 7, opsize));
        reg_write(vm, op & 7, opsize, a);
        break;
    }
    case 0x98: /* cwde / cbw */
        if (opsize == 4) {
            vm->r[EAX] = (uint32_t)(int32_t)(int16_t)vm->r[EAX];
        } else {
            reg_write(vm, EAX, 2, (uint32_t)(int32_t)(int8_t)vm->r[EAX]);
        }
        break;
    case 0x99: /* cdq / cwd */
        if (opsize == 4) {
            vm->r[EDX] = (vm->r[EAX] & 0x80000000u) ? 0xFFFFFFFFu : 0;
        } else {
            reg_write(vm, EDX, 2, (vm->r[EAX] & 0x8000u) ? 0xFFFFu : 0);
        }
        break;
    case 0x9C:
        push(vm, vm->eflags, 4);
        break;
    case 0x9D:
        vm->eflags = (pop(vm, 4) & (FL_ARITH | FL_DF)) | 0x202u;
        break;
    case 0x9E: /* sahf */
        vm->eflags = (vm->eflags & ~0xD5u) | ((vm->r[EAX] >> 8) & 0xD5u);
        break;
    case 0x9F: /* lahf */
        reg_write(vm, 4, 1, (vm->eflags & 0xD5u) | 2u);
        break;

    case 0xA0: case 0xA1: { /* mov al/eax, [moffs] */
        int size = op == 0xA0 ? 1 : opsize;
        uint32_t a = fetch32(vm) + seg;

        reg_write(vm, EAX, size, rd(vm, a, size));
        break;
    }
    case 0xA2: case 0xA3: {
        int size = op == 0xA2 ? 1 : opsize;
        uint32_t a = fetch32(vm) + seg;

        wr(vm, a, size, reg_read(vm, EAX, size));
        break;
    }
    case 0xA4: case 0xA6: case 0xAA: case 0xAC: case 0xAE:
        string_op(vm, op, 1, rep);
        break;
    case 0xA5: case 0xA7: case 0xAB: case 0xAD: case 0xAF:
        string_op(vm, op, opsize, rep);
        break;
    case 0xA8:
        alu(vm, 4, reg_read(vm, EAX, 1), fetch8(vm), 1);
        break;
    case 0xA9:
        alu(vm, 4, reg_read(vm, EAX, opsize), fetch_imm(vm, opsize), opsize);
        break;

    case 0xB0: case 0xB1: case 0xB2: case 0xB3:
    case 0xB4: case 0xB5: case 0xB6: case 0xB7:
        reg_write(vm, op & 7, 1, fetch8(vm));
        break;
    case 0xB8: case 0xB9: case 0xBA: case 0xBB:
    case 0xBC: case 0xBD: case 0xBE: case 0xBF:
        reg_write(vm, op & 7, opsize, fetch_imm(vm, opsize));
        break;

    case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3: {
        int size = (op & 1u) ? opsize : 1;
        uint32_t count, v;

        modrm_decode(vm, &m, seg);
        if (op == 0xC0 || op == 0xC1) {
            count = fetch8(vm);
        } else if (op == 0xD0 || op == 0xD1) {
            count = 1;
        } else {
            count = vm->r[ECX] & 0xFFu;
        }
        v = shift_op(vm, m.reg, rm_read(vm, &m, size), count, size);
        if (vm->pending_status < 0) {
            rm_write(vm, &m, size, v);
        }
        break;
    }
    case 0xC2: {
        uint32_t extra = fetch16(vm);

        vm->eip = pop(vm, 4);
        vm->r[ESP] += extra;
        break;
    }
    case 0xC3:
        vm->eip = pop(vm, 4);
        break;
    case 0xDB:
        if (fetch8(vm) != 0xE3u) {
            wvm_fail(vm, WINVM_ERR_OPCODE, vm->insn_eip,
                     "instrucao x87 (FPU) nao suportada");
        }
        break;
    case 0xC6: case 0xC7: {
        int size = op == 0xC6 ? 1 : opsize;

        modrm_decode(vm, &m, seg);
        rm_write(vm, &m, size, fetch_imm(vm, size));
        break;
    }
    case 0xC9: /* leave */
        vm->r[ESP] = vm->r[EBP];
        vm->r[EBP] = pop(vm, 4);
        break;
    case 0xCC:
        wvm_fail(vm, WINVM_ERR_OPCODE, vm->insn_eip, "int3 (breakpoint)");
        break;
    case 0xCD:
        wvm_fail(vm, WINVM_ERR_OPCODE, vm->insn_eip,
                 "interrupcao de software nao suportada");
        break;
    case 0xE8: {
        int32_t rel = (int32_t)fetch32(vm);

        push(vm, vm->eip, 4);
        vm->eip += (uint32_t)rel;
        break;
    }
    case 0xE9: {
        int32_t rel = (int32_t)fetch32(vm);

        vm->eip += (uint32_t)rel;
        break;
    }
    case 0xEB: {
        int32_t rel = (int8_t)fetch8(vm);

        vm->eip += (uint32_t)rel;
        break;
    }
    case 0xF4:
        wvm_fail(vm, WINVM_ERR_OPCODE, vm->insn_eip, "hlt em modo usuario");
        break;
    case 0xF5:
        vm->eflags ^= FL_CF;
        break;
    case 0xF6:
        group3(vm, 1, seg);
        break;
    case 0xF7:
        group3(vm, opsize, seg);
        break;
    case 0xF8:
        vm->eflags &= ~FL_CF;
        break;
    case 0xF9:
        vm->eflags |= FL_CF;
        break;
    case 0xFC:
        vm->eflags &= ~FL_DF;
        break;
    case 0xFD:
        vm->eflags |= FL_DF;
        break;
    case 0xFE: case 0xFF: {
        int size = op == 0xFE ? 1 : opsize;

        modrm_decode(vm, &m, seg);
        switch (m.reg) {
        case 0:
        case 1:
            rm_write(vm, &m, size,
                     incdec(vm, rm_read(vm, &m, size), size, m.reg));
            break;
        case 2: { /* call near indirect */
            uint32_t target = rm_read(vm, &m, 4);

            push(vm, vm->eip, 4);
            vm->eip = target;
            break;
        }
        case 4:
            vm->eip = rm_read(vm, &m, 4);
            break;
        case 6:
            push(vm, rm_read(vm, &m, opsize), opsize);
            break;
        default:
            wvm_fail(vm, WINVM_ERR_OPCODE, vm->insn_eip,
                     "grupo FF: operacao nao suportada");
            break;
        }
        break;
    }

    case 0x0F: {
        uint8_t op2 = fetch8(vm);

        if (op2 >= 0x80 && op2 <= 0x8F) {
            int32_t rel = (int32_t)fetch32(vm);

            if (condition(vm, op2 & 15u)) {
                vm->eip += (uint32_t)rel;
            }
        } else if (op2 >= 0x90 && op2 <= 0x9F) {
            modrm_decode(vm, &m, seg);
            rm_write(vm, &m, 1, condition(vm, op2 & 15u) ? 1u : 0u);
        } else if (op2 >= 0x40 && op2 <= 0x4F) {
            uint32_t v;

            modrm_decode(vm, &m, seg);
            v = rm_read(vm, &m, opsize);
            if (condition(vm, op2 & 15u)) {
                reg_write(vm, m.reg, opsize, v);
            }
        } else if (op2 == 0xA3) {
            uint32_t bits = (uint32_t)opsize * 8u;
            uint32_t bit_index;

            modrm_decode(vm, &m, seg);
            bit_index = reg_read(vm, m.reg, opsize);
            if (m.mod == 3u) {
                bit_index &= bits - 1u;
            } else {
                int32_t signed_index = (int32_t)bit_index;
                int32_t element_offset = signed_index / (int32_t)bits;

                if (signed_index < 0 && signed_index % (int32_t)bits != 0) {
                    --element_offset;
                }
                m.address += (uint32_t)(element_offset * opsize);
                bit_index &= bits - 1u;
            }
            set_flag(vm, FL_CF,
                     (rm_read(vm, &m, opsize) & (1u << bit_index)) != 0u);
        } else if (op2 == 0xBA) {
            uint32_t bits = (uint32_t)opsize * 8u;
            uint32_t bit_index;

            modrm_decode(vm, &m, seg);
            bit_index = fetch8(vm);
            if (m.reg < 4u) {
                wvm_fail(vm, WINVM_ERR_OPCODE, vm->insn_eip,
                         "grupo 0F BA: operacao nao suportada");
                break;
            }
            if (m.mod == 3u) {
                bit_index &= bits - 1u;
            } else {
                m.address += (bit_index / bits) * (uint32_t)opsize;
                bit_index %= bits;
            }
            uint32_t value = rm_read(vm, &m, opsize);
            uint32_t mask = 1u << bit_index;
            set_flag(vm, FL_CF, (value & mask) != 0u);
            if (m.reg == 5u) {
                rm_write(vm, &m, opsize, value | mask);
            } else if (m.reg == 6u) {
                rm_write(vm, &m, opsize, value & ~mask);
            } else if (m.reg == 7u) {
                rm_write(vm, &m, opsize, value ^ mask);
            }
        } else if (op2 == 0xA4 || op2 == 0xA5) {
            uint32_t bits = (uint32_t)opsize * 8u;
            uint32_t count;
            uint32_t destination;
            uint32_t source;
            uint32_t result;
            uint32_t carry;

            modrm_decode(vm, &m, seg);
            count = op2 == 0xA4 ? fetch8(vm) : (vm->r[ECX] & 0xFFu);
            count &= 31u;
            if (count == 0u) {
                break;
            }

            destination = rm_read(vm, &m, opsize);
            source = reg_read(vm, m.reg, opsize);
            if (count < bits) {
                result = (destination << count) |
                         (source >> (bits - count));
                carry = (destination >> (bits - count)) & 1u;
            } else if (count == bits) {
                result = source;
                carry = destination & 1u;
            } else {
                uint32_t source_shift = count - bits;
                result = source << source_shift;
                carry = (source >> (bits - source_shift)) & 1u;
            }
            rm_write(vm, &m, opsize, result);
            set_flag(vm, FL_CF, carry != 0u);
            if (count == 1u) {
                set_flag(vm, FL_OF,
                         ((result & size_sign(opsize)) != 0u) !=
                             (carry != 0u));
            }
            set_szp(vm, result, opsize);
        } else if (op2 == 0xAC || op2 == 0xAD) {
            uint32_t bits = (uint32_t)opsize * 8u;
            uint32_t count;
            uint32_t destination;
            uint32_t source;
            uint32_t result;
            uint32_t carry;

            modrm_decode(vm, &m, seg);
            count = op2 == 0xAC ? fetch8(vm) : (vm->r[ECX] & 0xFFu);
            count &= 31u;
            if (count == 0u) {
                break;
            }

            destination = rm_read(vm, &m, opsize);
            source = reg_read(vm, m.reg, opsize);
            if (count < bits) {
                result = (destination >> count) |
                         (source << (bits - count));
                carry = (destination >> (count - 1u)) & 1u;
            } else if (count == bits) {
                result = source;
                carry = (destination >> (bits - 1u)) & 1u;
            } else {
                uint32_t source_shift = count - bits;

                result = source >> source_shift;
                carry = (source >> (source_shift - 1u)) & 1u;
            }
            rm_write(vm, &m, opsize, result);
            set_flag(vm, FL_CF, carry != 0u);
            if (count == 1u) {
                set_flag(vm, FL_OF,
                         ((result & size_sign(opsize)) != 0u) !=
                             (carry != 0u));
            }
            set_szp(vm, result, opsize);
        } else if (op2 == 0xAF) {
            int64_t p;

            modrm_decode(vm, &m, seg);
            p = (int64_t)sign_extend(reg_read(vm, m.reg, opsize), opsize) *
                sign_extend(rm_read(vm, &m, opsize), opsize);
            reg_write(vm, m.reg, opsize, (uint32_t)p);
            set_flag(vm, FL_CF, p != sign_extend((uint32_t)p, opsize));
            set_flag(vm, FL_OF, (vm->eflags & FL_CF) != 0);
        } else if (op2 == 0xB0 || op2 == 0xB1) {
            int size = op2 == 0xB0 ? 1 : opsize;
            uint32_t destination;
            uint32_t accumulator;

            modrm_decode(vm, &m, seg);
            destination = rm_read(vm, &m, size);
            accumulator = reg_read(vm, EAX, size);
            (void)alu(vm, 7, accumulator, destination, size);
            if (vm->pending_status < 0) {
                if ((vm->eflags & FL_ZF) != 0u) {
                    rm_write(vm, &m, size, reg_read(vm, m.reg, size));
                } else {
                    reg_write(vm, EAX, size, destination);
                }
            }
        } else if (op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF) {
            int src = (op2 & 1u) ? 2 : 1;
            uint32_t v;

            modrm_decode(vm, &m, seg);
            v = rm_read(vm, &m, src);
            if (op2 >= 0xBE) {
                v = (uint32_t)sign_extend(v, src);
            }
            reg_write(vm, m.reg, opsize, v);
        } else if (op2 >= 0xC8 && op2 <= 0xCF) { /* bswap */
            uint32_t v = vm->r[op2 & 7];

            vm->r[op2 & 7] = (v >> 24) | ((v >> 8) & 0xFF00u) |
                             ((v << 8) & 0xFF0000u) | (v << 24);
        } else if (op2 == 0x1F) { /* nop Ev */
            modrm_decode(vm, &m, seg);
        } else if (op2 == 0xA2) { /* cpuid: CPU generica sem extensoes */
            vm->r[EAX] = 1;
            vm->r[EBX] = 0x75786554u; /* "Texu" */
            vm->r[EDX] = 0x534F6773u; /* "gsOS" */
            vm->r[ECX] = 0x4D562D4Eu; /* "N-VM" */
        } else if (op2 == 0x0B) {
            wvm_fail(vm, WINVM_ERR_OPCODE, vm->insn_eip, "ud2");
        } else {
            wvm_fail(vm, WINVM_ERR_OPCODE, vm->insn_eip,
                     "instrucao 0F nao suportada");
        }
        break;
    }

    default:
        wvm_fail(vm, WINVM_ERR_OPCODE, vm->insn_eip,
                 (op >= 0xD8 && op <= 0xDF) ? "instrucao x87 (FPU) nao suportada"
                                            : "instrucao nao suportada");
        break;
    }
}