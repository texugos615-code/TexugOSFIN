/* Carregador PE32 (x86) do WinVM: mapeia secoes, relocacoes e importacoes. */
#include "winvm_internal.h"

#define IMAGE_FILE_DLL 0x2000u

static uint16_t f16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t f32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int bad(struct wvm *vm, const char *message)
{
    wvm_fail(vm, WINVM_ERR_FORMAT, 0, message);
    return -1;
}

int winvm_is_pe32(const uint8_t *file, uint32_t size)
{
    uint32_t pe;

    if (!file || size < 0x40 || file[0] != 'M' || file[1] != 'Z') {
        return 0;
    }
    pe = f32(file + 0x3C);
    if (pe > size || size - pe < 0x18 + 0xE0) {
        return 0;
    }
    return file[pe] == 'P' && file[pe + 1] == 'E' && file[pe + 2] == 0 &&
           file[pe + 3] == 0 && f16(file + pe + 4) == 0x014Cu &&
           f16(file + pe + 24) == 0x010Bu;
}

static uint32_t align_up(uint32_t v, uint32_t a)
{
    return (v + a - 1u) & ~(a - 1u);
}

/* Le string ASCII do guest (limitada) para buffer host. */
uint32_t wvm_read_cstring(struct wvm *vm, uint32_t address, char *out,
                          uint32_t capacity)
{
    uint32_t i = 0;

    while (i + 1 < capacity) {
        char c = (char)wvm_rd8(vm, address + i);

        if (c == 0 || vm->pending_status >= 0) {
            break;
        }
        out[i++] = c;
    }
    out[i] = 0;
    return i;
}

static int apply_relocations(struct wvm *vm, uint32_t base, uint32_t rva,
                             uint32_t size, uint32_t delta)
{
    uint32_t offset = 0;

    while (offset + 8 <= size) {
        uint32_t page = wvm_rd32(vm, base + rva + offset);
        uint32_t block = wvm_rd32(vm, base + rva + offset + 4);
        uint32_t count, i;

        if (block < 8 || block > size - offset) {
            return bad(vm, "tabela de relocacao invalida");
        }
        count = (block - 8) / 2;
        for (i = 0; i < count; i++) {
            uint16_t entry = wvm_rd16(vm, base + rva + offset + 8 + i * 2);
            uint32_t type = entry >> 12, where = base + page + (entry & 0xFFFu);

            if (type == 0) {
                continue;
            }
            if (type != 3) {
                return bad(vm, "tipo de relocacao nao suportado");
            }
            wvm_wr32(vm, where, wvm_rd32(vm, where) + delta);
            if (vm->pending_status >= 0) {
                return -1;
            }
        }
        offset += block;
    }
    return 0;
}

static int bind_imports(struct wvm *vm, uint32_t base, uint32_t rva,
                        uint32_t size)
{
    uint32_t d;

    for (d = 0; d < 128; d++) {
        uint32_t desc = base + rva + d * 20u;
        uint32_t oft, name_rva, ft, i;
        char dll[40];

        if (d * 20u + 20u > size) {
            break;
        }
        oft = wvm_rd32(vm, desc);
        name_rva = wvm_rd32(vm, desc + 12);
        ft = wvm_rd32(vm, desc + 16);
        if (name_rva == 0 && ft == 0) {
            break;
        }
        wvm_read_cstring(vm, base + name_rva, dll, sizeof(dll));
        if (oft == 0) {
            oft = ft;
        }
        for (i = 0; i < 2048; i++) {
            uint32_t entry = wvm_rd32(vm, base + oft + i * 4u);
            struct wvm_thunk *t;
            char fn[40];
            uint32_t n, k;

            if (vm->pending_status >= 0) {
                return -1;
            }
            if (entry == 0) {
                break;
            }
            if (vm->thunk_count >= WVM_MAX_THUNKS) {
                return bad(vm, "importacoes demais");
            }
            if (entry & 0x80000000u) {
                /* importacao por ordinal: sem tabela de nomes, vira stub */
                fn[0] = '#';
                n = entry & 0xFFFFu;
                k = 1;
                if (n == 0) {
                    fn[k++] = '0';
                }
                {
                    char tmp[8];
                    int len = 0;

                    while (n) {
                        tmp[len++] = (char)('0' + n % 10u);
                        n /= 10u;
                    }
                    while (len) {
                        fn[k++] = tmp[--len];
                    }
                }
                fn[k] = 0;
            } else {
                wvm_read_cstring(vm, base + entry + 2, fn, sizeof(fn));
            }
            t = &vm->thunks[vm->thunk_count];
            t->api = (entry & 0x80000000u) ? 0 : wvm_api_find(fn);
            for (n = 0; dll[n] && n < 20; n++) {
                t->name[n] = dll[n];
            }
            t->name[n++] = '!';
            for (k = 0; fn[k] && n + 1 < sizeof(t->name); k++) {
                t->name[n++] = fn[k];
            }
            t->name[n] = 0;
            wvm_wr32(vm, base + ft + i * 4u,
                     vm->thunk_base + vm->thunk_count * WVM_THUNK_STRIDE);
            vm->thunk_count++;
        }
    }
    return vm->pending_status >= 0 ? -1 : 0;
}

int wvm_pe_load(struct wvm *vm, const uint8_t *file, uint32_t size)
{
    uint32_t pe, nsec, optsize, opt, sec, i;
    uint32_t image_base, image_size, headers, entry, salign;
    uint32_t load, delta, reloc_rva, reloc_size, imp_rva, imp_size;
    uint32_t cursor, stack_size, teb, peb, cmd;
    uint16_t characteristics;
    int relocated = 0;

    if (!winvm_is_pe32(file, size)) {
        return bad(vm, "nao e um executavel PE32 x86 (32 bits)");
    }
    pe = f32(file + 0x3C);
    nsec = f16(file + pe + 6);
    optsize = f16(file + pe + 20);
    characteristics = f16(file + pe + 22);
    opt = pe + 24;
    if (characteristics & IMAGE_FILE_DLL) {
        return bad(vm, "DLLs nao podem ser executadas diretamente");
    }
    if (nsec == 0 || nsec > 96 || optsize < 0xE0 ||
        opt + optsize > size || opt + optsize + nsec * 40u > size) {
        return bad(vm, "cabecalhos PE invalidos");
    }
    entry = f32(file + opt + 16);
    image_base = f32(file + opt + 28);
    salign = f32(file + opt + 32);
    image_size = f32(file + opt + 56);
    headers = f32(file + opt + 60);
    vm->subsystem = (uint8_t)f16(file + opt + 68);
    imp_rva = f32(file + opt + 96 + 8);
    imp_size = f32(file + opt + 96 + 12);
    reloc_rva = f32(file + opt + 96 + 40);
    reloc_size = f32(file + opt + 96 + 44);

    if (salign < WVM_PAGE) {
        salign = WVM_PAGE;
    }
    if (image_size == 0 || image_size > vm->mem_size / 2 ||
        headers > size || headers > image_size) {
        return bad(vm, "imagem grande demais para a memoria da VM");
    }
    image_size = align_up(image_size, WVM_PAGE);

    /* escolhe onde carregar: com relocacao, prefere o inicio da memoria
     * (deixa mais espaco para pilha e heap); sem ela, so o endereco
     * preferido serve */
    load = image_base;
    {
        int fits = image_base >= 0x10000u && image_base % WVM_PAGE == 0 &&
                   image_size <= vm->mem_size - image_base;
        int has_relocs = reloc_rva != 0 && reloc_size != 0;

        if (!fits || (has_relocs && image_base > vm->mem_size / 4)) {
            if (!has_relocs) {
                return bad(vm, "imagem nao cabe no endereco preferido e nao "
                               "tem tabela de relocacao");
            }
            load = 0x10000u;
            relocated = 1;
        }
    }
    delta = load - image_base;

    if (headers) {
        wvm_copy(vm->mem + load, file, headers);
    }
    sec = opt + optsize;
    for (i = 0; i < nsec; i++) {
        const uint8_t *s = file + sec + i * 40u;
        uint32_t vsize = f32(s + 8), va = f32(s + 12);
        uint32_t raw = f32(s + 16), rawptr = f32(s + 20), copy;

        copy = raw < vsize || vsize == 0 ? raw : vsize;
        if (copy == 0) {
            continue;
        }
        if (rawptr > size || copy > size - rawptr) {
            return bad(vm, "secao fora do arquivo");
        }
        if (va > image_size || copy > image_size - va) {
            return bad(vm, "secao fora da imagem");
        }
        wvm_copy(vm->mem + load + va, file + rawptr, copy);
    }

    vm->image_base = load;
    vm->image_size = image_size;
    vm->entry = load + entry;
    if (entry == 0 || entry >= image_size) {
        return bad(vm, "ponto de entrada invalido");
    }

    /* regioes do sistema logo apos a imagem */
    cursor = load + image_size;
    vm->thunk_base = cursor;
    cursor += WVM_PAGE;
    teb = cursor;
    peb = cursor + WVM_PAGE;
    cmd = cursor + 2 * WVM_PAGE;
    cursor += 3 * WVM_PAGE;
    stack_size = vm->mem_size / 8;
    if (stack_size > 0x100000u) {
        stack_size = 0x100000u;
    }
    if (stack_size < 0x10000u) {
        stack_size = 0x10000u;
    }
    if (cursor > vm->mem_size || vm->mem_size - cursor < stack_size + 0x10000u) {
        return bad(vm, "memoria insuficiente para pilha e heap");
    }
    cursor += stack_size;
    vm->heap_base = cursor;
    vm->heap_end = vm->mem_size;
    vm->heap_brk = cursor;
    vm->cmdline_addr = cmd;

    /* thunk 0: retorno do ponto de entrada */
    vm->thunk_count = 1;
    vm->thunks[0].api = 0;
    vm->thunks[0].name[0] = 0;

    /* TEB/PEB minimos */
    vm->fs_base = teb;
    wvm_wr32(vm, teb + 0x00, 0xFFFFFFFFu);
    wvm_wr32(vm, teb + 0x04, cursor);              /* stack base */
    wvm_wr32(vm, teb + 0x08, cursor - stack_size); /* stack limit */
    wvm_wr32(vm, teb + 0x18, teb);
    wvm_wr32(vm, teb + 0x20, 0x100);
    wvm_wr32(vm, teb + 0x24, 0x101);
    wvm_wr32(vm, teb + 0x30, peb);
    wvm_wr32(vm, peb + 0x08, load);

    if (relocated && apply_relocations(vm, load, reloc_rva, reloc_size, delta)) {
        return -1;
    }
    if (imp_rva && imp_size && bind_imports(vm, load, imp_rva, imp_size)) {
        return -1;
    }
    return vm->pending_status >= 0 ? -1 : 0;
}