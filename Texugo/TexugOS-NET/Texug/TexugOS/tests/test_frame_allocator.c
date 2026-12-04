#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "frame_allocator.h"

#define PAGE_SIZE 4096u
#define TEST_BASE 0x00100000u
#define TEST_PAGE_COUNT 16u

int main(void)
{
    struct e820_entry memory = {
        .base = TEST_BASE,
        .length = TEST_PAGE_COUNT * PAGE_SIZE,
        .type = 1u,
        .attributes = 1u,
    };
    uint32_t limit = TEST_BASE + TEST_PAGE_COUNT * PAGE_SIZE;

    frame_allocator_initialize(&memory, 1u);
    assert(frame_allocate_contiguous(1u, TEST_BASE) == FRAME_INVALID);
    uint32_t bounded = frame_allocate_contiguous(
        4u, TEST_BASE + 4u * PAGE_SIZE);
    assert(bounded == TEST_BASE);
    assert(frame_allocate_contiguous(1u, TEST_BASE + 4u * PAGE_SIZE) ==
           FRAME_INVALID);
    for (uint32_t offset = 0u; offset < 4u * PAGE_SIZE;
         offset += PAGE_SIZE) {
        assert(frame_free(bounded + offset));
    }

    frame_allocator_initialize(&memory, 1u);
    assert(frame_free_count() == TEST_PAGE_COUNT);

    uint32_t first = frame_allocate_contiguous(4u, limit);
    uint32_t second = frame_allocate_contiguous(4u, limit);
    uint32_t third = frame_allocate_contiguous(8u, limit);
    assert(first == TEST_BASE);
    assert(second == TEST_BASE + 4u * PAGE_SIZE);
    assert(third == TEST_BASE + 8u * PAGE_SIZE);
    assert(frame_free_count() == 0u);
    assert(frame_allocate_contiguous(1u, limit) == FRAME_INVALID);

    for (uint32_t offset = 0u; offset < 4u * PAGE_SIZE;
         offset += PAGE_SIZE) {
        assert(frame_free(second + offset));
    }
    for (uint32_t offset = 0u; offset < 8u * PAGE_SIZE;
         offset += PAGE_SIZE) {
        assert(frame_free(third + offset));
    }
    assert(frame_free_count() == 12u);
    assert(frame_allocate_contiguous(12u, limit) == second);
    assert(frame_free_count() == 0u);
    assert(frame_allocate_contiguous(1u, limit) == FRAME_INVALID);

    puts("Frame allocator contiguous allocation test passed");
    return 0;
}
