#include <stdio.h>
#include <stdlib.h>

#include "../winvm/winvm_internal.h"

static uint8_t guest_memory[0x50000];

static void check(int condition, const char *description)
{
    if (!condition) {
        fprintf(stderr, "FAIL %s\n", description);
        exit(1);
    }
}

static void prepare_cmpxchg(struct wvm *vm, uint32_t expected,
                            uint32_t memory_value)
{
    static const uint8_t instruction[] = {
        0xf0u, 0x0fu, 0xb1u, 0x0du, 0x00u, 0x30u, 0x00u, 0x00u,
    };
    for (uint32_t index = 0u; index < sizeof(instruction); ++index) {
        guest_memory[0x2000u + index] = instruction[index];
    }
    vm->mem = guest_memory;
    vm->mem_size = sizeof(guest_memory);
    vm->eip = 0x2000u;
    vm->pending_status = -1;
    vm->eflags = 0x202u;
    vm->r[EAX] = expected;
    vm->r[ECX] = 0x22222222u;
    wvm_wr32(vm, 0x3000u, memory_value);
}

int main(void)
{
    struct wvm vm = {0};

    prepare_cmpxchg(&vm, 0x11111111u, 0x11111111u);
    wvm_cpu_step(&vm);
    check(vm.pending_status < 0 && wvm_rd32(&vm, 0x3000u) == 0x22222222u &&
              vm.r[EAX] == 0x11111111u &&
              (vm.eflags & FL_ZF) != 0u,
          "LOCK CMPXCHG stores the source when EAX matches");

    prepare_cmpxchg(&vm, 0x11111111u, 0x33333333u);
    wvm_cpu_step(&vm);
    check(vm.pending_status < 0 && wvm_rd32(&vm, 0x3000u) == 0x33333333u &&
              vm.r[EAX] == 0x33333333u &&
              (vm.eflags & FL_ZF) == 0u,
          "LOCK CMPXCHG loads the destination when EAX differs");

    vm = (struct wvm){0};
    vm.mem = guest_memory;
    vm.mem_size = sizeof(guest_memory);
    vm.pending_status = -1;
    vm.thunk_base = 0x40000u;
    vm.r[ESP] = 0x4000u;
    wvm_wr32(&vm, 0x4000u, 0x2222u);
    wvm_wr32(&vm, 0x4004u, 0x2500u);
    wvm_wr32(&vm, 0x4008u, 0x2504u);
    wvm_wr32(&vm, 0x2500u, 0x3000u);
    guest_memory[0x3000u] = 0xb8u;
    guest_memory[0x3001u] = 0x77u;
    guest_memory[0x3002u] = 0u;
    guest_memory[0x3003u] = 0u;
    guest_memory[0x3004u] = 0u;
    guest_memory[0x3005u] = 0xc3u;
    const struct wvm_api *initterm = wvm_api_find("_initterm");
    check(initterm != 0, "CRT initializer API is registered");
    (void)initterm->function(&vm);
    check(vm.gui_api_transfer != 0u && vm.eip == 0x3000u,
          "_initterm transfers control to non-null callbacks");
    vm.gui_api_transfer = 0u;
    wvm_cpu_step(&vm);
    wvm_cpu_step(&vm);
    check(vm.eip == vm.thunk_base + WVM_GUI_RETURN_OFFSET,
          "CRT initializer returns through the VM sentinel");
    wvm_api_dispatch(&vm, WVM_MAX_THUNKS);
    check(vm.crt_init_active == 0u && vm.eip == 0x2222u &&
              vm.r[ESP] == 0x4004u && vm.r[EAX] == 0x77u,
          "_initterm resumes its caller after all initializers return");

    vm.eip = 0x2100u;
    vm.pending_status = -1;
    guest_memory[0x2100u] = 0xDBu;
    guest_memory[0x2101u] = 0xE3u;
    wvm_cpu_step(&vm);
    check(vm.pending_status < 0 && vm.eip == 0x2102u,
          "FNINIT is accepted without emulating an x87 register file");

    vm.eip = 0x2120u;
    vm.pending_status = -1;
    guest_memory[0x2120u] = 0x0Fu;
    guest_memory[0x2121u] = 0xADu;
    guest_memory[0x2122u] = 0xFEu;
    vm.r[ESI] = 0x8123456Fu;
    vm.r[EDI] = 0x12345678u;
    vm.r[ECX] = 4u;
    vm.eflags = 0x202u;
    wvm_cpu_step(&vm);
    check(vm.pending_status < 0 && vm.eip == 0x2123u &&
              vm.r[ESI] == 0x88123456u &&
              (vm.eflags & (FL_CF | FL_OF | FL_SF | FL_ZF | FL_PF)) ==
                  (FL_CF | FL_SF | FL_PF),
          "SHRD r/m32,r32,CL shifts the source into the destination");

    vm.eip = 0x2130u;
    vm.pending_status = -1;
    guest_memory[0x2130u] = 0x0Fu;
    guest_memory[0x2131u] = 0xA4u;
    guest_memory[0x2132u] = 0xCBu;
    guest_memory[0x2133u] = 0x10u;
    vm.r[EBX] = 0x89abcdefu;
    vm.r[ECX] = 0x12345678u;
    vm.eflags = 0x202u;
    wvm_cpu_step(&vm);
    check(vm.pending_status < 0 && vm.eip == 0x2134u &&
              vm.r[EBX] == 0xcdef1234u && (vm.eflags & FL_CF) != 0u,
          "SHLD r/m32,r32,imm8 shifts the source into the destination");

    vm.eip = 0x2150u;
    vm.pending_status = -1;
    guest_memory[0x2150u] = 0x0Fu;
    guest_memory[0x2151u] = 0xBAu;
    guest_memory[0x2152u] = 0xE0u;
    guest_memory[0x2153u] = 0x0Fu;
    vm.r[EAX] = 1u << 15;
    vm.eflags = 0x202u;
    wvm_cpu_step(&vm);
    check(vm.pending_status < 0 && vm.eip == 0x2154u &&
              vm.r[EAX] == (1u << 15) && (vm.eflags & FL_CF) != 0u,
          "BT r/m32,imm8 tests the selected register bit");

    vm.eip = 0x2160u;
    vm.pending_status = -1;
    guest_memory[0x2160u] = 0x0Fu;
    guest_memory[0x2161u] = 0xBAu;
    guest_memory[0x2162u] = 0xE8u;
    guest_memory[0x2163u] = 0x0Fu;
    vm.r[EAX] = 0u;
    vm.eflags = 0x202u;
    wvm_cpu_step(&vm);
    check(vm.pending_status < 0 && vm.r[EAX] == (1u << 15) &&
              (vm.eflags & FL_CF) == 0u,
          "BTS r/m32,imm8 sets the selected register bit");

    vm.eip = 0x2140u;
    vm.pending_status = -1;
    guest_memory[0x2140u] = 0x0Fu;
    guest_memory[0x2141u] = 0xA3u;
    guest_memory[0x2142u] = 0xC8u;
    vm.r[EAX] = 1u << 5;
    vm.r[ECX] = 5u;
    vm.eflags = 0x202u;
    wvm_cpu_step(&vm);
    check(vm.pending_status < 0 && vm.r[EAX] == (1u << 5) &&
              (vm.eflags & FL_CF) != 0u,
          "BT register form sets CF from the selected destination bit");

    vm.eip = 0x2160u;
    vm.pending_status = -1;
    guest_memory[0x2160u] = 0x0Fu;
    guest_memory[0x2161u] = 0xA3u;
    guest_memory[0x2162u] = 0x08u;
    vm.r[EAX] = 0x3004u;
    vm.r[ECX] = 0xffffffffu;
    vm.eflags = 0x242u;
    wvm_wr32(&vm, 0x3000u, 0x80000000u);
    wvm_cpu_step(&vm);
    check(vm.pending_status < 0 && (vm.eflags & FL_CF) != 0u &&
              (vm.eflags & FL_ZF) != 0u,
          "BT memory form handles negative indexes and preserves other flags");

    puts("WinVM CPU compatibility tests passed");
    return 0;
}
