#ifndef TEXUGOS_PAGING_H
#define TEXUGOS_PAGING_H

#include <stdint.h>

#define PAGING_USER_PAGE_SIZE 4096u
#define PAGING_IDENTITY_TABLE_COUNT 16u
#define PAGING_IDENTITY_MAP_BYTES \
    (PAGING_IDENTITY_TABLE_COUNT * 1024u * PAGING_USER_PAGE_SIZE)
#define PAGING_USER_CODE_MAX_SIZE (10u * 1024u * 1024u)
#define PAGING_USER_CODE_PAGE_COUNT \
    (PAGING_USER_CODE_MAX_SIZE / PAGING_USER_PAGE_SIZE)
#define PAGING_USER_PAGE_COUNT (PAGING_USER_CODE_PAGE_COUNT + 1u)

void paging_initialize(void);
int paging_map_mmio(uint32_t address, uint32_t size);
int paging_set_user_page(uint32_t address, int user, int writable);
int paging_map_user_page(uint32_t address, uint32_t physical_address,
                         int writable);
int paging_unmap_user_page(uint32_t address);
uint32_t paging_fault_address(void);

#endif
