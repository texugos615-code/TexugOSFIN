#include <stdint.h>

#include "bios_disk.h"
#include "console.h"
#include "pic.h"

#define BIOS_DISK_OPERATION_PROBE 1u
#define BIOS_DISK_OPERATION_PARAMETERS 2u
#define BIOS_DISK_OPERATION_READ 3u
#define BIOS_DISK_OPERATION_WRITE 4u
#define BIOS_DISK_OPERATION_GEOMETRY 8u
#define BIOS_DISK_OPERATION_CHS_READ 9u
#define BIOS_DISK_OPERATION_CHS_WRITE 10u
#define BIOS_DISK_SECTOR_SIZE 512u
#define BIOS_DISK_DAP_ADDRESS 0x6000u
#define BIOS_DISK_BUFFER_ADDRESS 0x8000u
#define BIOS_DISK_PARAMETERS_ADDRESS 0x6400u
#define BIOS_DISK_BOOT_SECTOR_ADDRESS 0x5500u
#define BIOS_DISK_VOLUME_BOOT_SECTOR_ADDRESS 0x5700u
#define BIOS_DISK_FSINFO_ADDRESS 0x5900u
#define BIOS_DISK_BACKUP_FSINFO_ADDRESS 0x5b00u
#define BIOS_DISK_PARTITION_COUNT 4u
#define BIOS_DISK_PARTITION_TABLE_OFFSET 446u
#define BIOS_DISK_PARTITION_FAT32 0x0bu
#define BIOS_DISK_PARTITION_FAT32_LBA 0x0cu
#define BIOS_DISK_CACHE_VOLUME_BOOT 0x01u
#define BIOS_DISK_CACHE_FSINFO 0x02u
#define BIOS_DISK_CACHE_BACKUP_FSINFO 0x04u

struct bios_disk_address_packet {
    uint8_t size;
    uint8_t reserved;
    uint16_t sector_count;
    uint16_t buffer_offset;
    uint16_t buffer_segment;
    uint64_t lba;
} __attribute__((packed));

static uint32_t total_sectors;
static uint32_t cache_partition_start;
static uint32_t cache_fsinfo_lba;
static uint32_t cache_backup_fsinfo_lba;
static uint8_t filesystem_cache;
static uint8_t first_write_reported;
static uint8_t first_runtime_read_reported;
static uint16_t chs_heads;
static uint16_t chs_sectors_per_track;
static uint16_t chs_max_cylinder;
static uint8_t chs_geometry_available;
static uint8_t runtime_chs_enabled;

extern int bios_int13_call(uint32_t operation);

static int call_bios(uint32_t operation)
{
    uint32_t flags = pic_enter_bios_mode();
    int result = bios_int13_call(operation);
    pic_leave_bios_mode(flags);
    return result;
}

static uint64_t read_u64(volatile const uint8_t *bytes)
{
    uint64_t value = 0u;
    for (uint32_t index = 0u; index < 8u; ++index) {
        value |= (uint64_t)bytes[index] << (index * 8u);
    }
    return value;
}

static uint16_t read_u16(volatile const uint8_t *bytes)
{
    return (uint16_t)bytes[0] | ((uint16_t)bytes[1] << 8);
}

static uint32_t read_u32(volatile const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static int initialize_chs_geometry(void)
{
    if (!call_bios(BIOS_DISK_OPERATION_GEOMETRY)) {
        return 0;
    }

    volatile const uint8_t *geometry = (volatile const uint8_t *)0x5404u;
    uint16_t cx = (uint16_t)geometry[0] | ((uint16_t)geometry[1] << 8);
    uint16_t dx = (uint16_t)geometry[2] | ((uint16_t)geometry[3] << 8);
    uint32_t maximum_cylinder =
        (cx >> 8) | ((uint32_t)(cx & 0x00c0u) << 2);
    uint32_t sectors_per_track = cx & 0x003fu;
    uint32_t heads = (dx >> 8) + 1u;
    if (sectors_per_track == 0u || heads == 0u ||
        maximum_cylinder > 1023u) {
        return 0;
    }

    chs_heads = (uint16_t)heads;
    chs_sectors_per_track = (uint16_t)sectors_per_track;
    chs_max_cylinder = (uint16_t)maximum_cylinder;
    return 1;
}

int bios_disk_initialize(void)
{
    total_sectors = 0u;
    filesystem_cache = 0u;
    first_runtime_read_reported = 3u;
    runtime_chs_enabled = 0u;
    volatile struct bios_disk_address_packet *packet =
        (volatile struct bios_disk_address_packet *)BIOS_DISK_DAP_ADDRESS;
    volatile uint8_t *parameters =
        (volatile uint8_t *)BIOS_DISK_PARAMETERS_ADDRESS;
    packet->size = sizeof(*packet);
    packet->reserved = 0u;
    packet->sector_count = 1u;
    packet->buffer_offset = BIOS_DISK_BUFFER_ADDRESS;
    packet->buffer_segment = 0u;
    packet->lba = 0u;

    console_write("Storage: BIOS EDD probe...\n");
    if (!call_bios(BIOS_DISK_OPERATION_PROBE)) {
        console_write("Storage: BIOS EDD probe failed\n");
        return 0;
    }

    console_write("Storage: BIOS EDD probe passed; reading parameters...\n");
    for (uint32_t index = 0u; index < 30u; ++index) {
        parameters[index] = 0u;
    }
    *(volatile uint16_t *)parameters = 30u;
    if (!call_bios(BIOS_DISK_OPERATION_PARAMETERS) ||
        parameters[24] != 0x00u || parameters[25] != 0x02u) {
        console_write("Storage: BIOS EDD parameters unavailable\n");
        return 0;
    }

    uint64_t sectors = read_u64(&parameters[16]);
    if (sectors == 0u) {
        console_write("Storage: BIOS reported an empty disk\n");
        return 0;
    }
    total_sectors = sectors > UINT32_MAX ? UINT32_MAX : (uint32_t)sectors;
    console_write("Storage: BIOS EDD parameters accepted\n");
    chs_geometry_available = initialize_chs_geometry();

    volatile const uint8_t *mbr =
        (volatile const uint8_t *)BIOS_DISK_BOOT_SECTOR_ADDRESS;
    if (mbr[510] != 0x55u || mbr[511] != 0xaau) {
        console_write("Storage: cached MBR is invalid; FAT32 metadata "
                      "will be read on demand.\n");
        first_runtime_read_reported = 0u;
        runtime_chs_enabled = chs_geometry_available;
        return 1;
    }

    cache_partition_start = 0u;
    for (uint32_t index = 0u; index < BIOS_DISK_PARTITION_COUNT; ++index) {
        uint32_t entry = BIOS_DISK_PARTITION_TABLE_OFFSET + index * 16u;
        uint8_t type = mbr[entry + 4u];
        if (type == BIOS_DISK_PARTITION_FAT32 ||
            type == BIOS_DISK_PARTITION_FAT32_LBA) {
            cache_partition_start = read_u32(&mbr[entry + 8u]);
            break;
        }
    }
    if (cache_partition_start == 0u ||
        cache_partition_start >= total_sectors ||
        !bios_disk_read_sector(cache_partition_start,
                               (uint8_t *)BIOS_DISK_VOLUME_BOOT_SECTOR_ADDRESS)) {
        console_write("Storage: could not cache FAT32 volume boot sector.\n");
        first_runtime_read_reported = 0u;
        runtime_chs_enabled = chs_geometry_available;
        return 1;
    }
    filesystem_cache |= BIOS_DISK_CACHE_VOLUME_BOOT;

    volatile const uint8_t *volume_boot =
        (volatile const uint8_t *)BIOS_DISK_VOLUME_BOOT_SECTOR_ADDRESS;
    uint32_t reserved_sectors = read_u16(&volume_boot[14]);
    uint32_t fsinfo_sector = read_u16(&volume_boot[48]);
    uint32_t backup_sector = read_u16(&volume_boot[50]);
    if (fsinfo_sector != 0u && fsinfo_sector < reserved_sectors &&
        fsinfo_sector < total_sectors - cache_partition_start) {
        cache_fsinfo_lba = cache_partition_start + fsinfo_sector;
        if (bios_disk_read_sector(cache_fsinfo_lba,
                                  (uint8_t *)BIOS_DISK_FSINFO_ADDRESS)) {
            filesystem_cache |= BIOS_DISK_CACHE_FSINFO;
        }
        if (backup_sector != 0u && backup_sector != 0xffffu &&
            backup_sector + fsinfo_sector < reserved_sectors &&
            backup_sector + fsinfo_sector <
                total_sectors - cache_partition_start) {
            cache_backup_fsinfo_lba =
                cache_partition_start + backup_sector + fsinfo_sector;
            if (bios_disk_read_sector(
                    cache_backup_fsinfo_lba,
                    (uint8_t *)BIOS_DISK_BACKUP_FSINFO_ADDRESS)) {
                filesystem_cache |= BIOS_DISK_CACHE_BACKUP_FSINFO;
            }
        }
    }
    console_write(chs_geometry_available
                      ? "Storage: FAT32 boot metadata cached; runtime CHS "
                        "enabled.\n"
                      : "Storage: FAT32 boot metadata cached; runtime EDD "
                        "enabled.\n");
    first_runtime_read_reported = 0u;
    runtime_chs_enabled = chs_geometry_available;
    return 1;
}

uint32_t bios_disk_sector_count(void)
{
    return total_sectors;
}

static int transfer_sector(uint32_t lba, uint32_t operation)
{
    if (total_sectors == 0u || lba >= total_sectors) {
        return 0;
    }
    if (runtime_chs_enabled != 0u) {
        uint32_t sectors_per_track = chs_sectors_per_track;
        uint32_t heads = chs_heads;
        uint32_t cylinder = lba / (sectors_per_track * heads);
        if (cylinder > chs_max_cylinder) {
            return 0;
        }
        uint32_t head = (lba / sectors_per_track) % heads;
        uint32_t sector = lba % sectors_per_track + 1u;
        volatile uint8_t *chs = (volatile uint8_t *)0x5408u;
        chs[0] = (uint8_t)cylinder;
        chs[1] = (uint8_t)(sector | ((cylinder >> 2) & 0xc0u));
        chs[2] = (uint8_t)head;
        uint32_t chs_operation =
            operation == BIOS_DISK_OPERATION_READ
                ? BIOS_DISK_OPERATION_CHS_READ
                : BIOS_DISK_OPERATION_CHS_WRITE;
        return call_bios(chs_operation);
    }

    volatile struct bios_disk_address_packet *packet =
        (volatile struct bios_disk_address_packet *)BIOS_DISK_DAP_ADDRESS;
    packet->size = sizeof(*packet);
    packet->reserved = 0u;
    packet->sector_count = 1u;
    packet->buffer_offset = BIOS_DISK_BUFFER_ADDRESS;
    packet->buffer_segment = 0u;
    packet->lba = lba;
    return call_bios(operation);
}

int bios_disk_read_sector(uint32_t lba, uint8_t *buffer)
{
    if (buffer != 0) {
        uint32_t cached_address = lba == 0u
                                      ? BIOS_DISK_BOOT_SECTOR_ADDRESS
                                      : 0u;
        if ((filesystem_cache & BIOS_DISK_CACHE_VOLUME_BOOT) != 0u &&
            lba == cache_partition_start) {
            cached_address = BIOS_DISK_VOLUME_BOOT_SECTOR_ADDRESS;
        } else if ((filesystem_cache & BIOS_DISK_CACHE_FSINFO) != 0u &&
                   lba == cache_fsinfo_lba) {
            cached_address = BIOS_DISK_FSINFO_ADDRESS;
        } else if ((filesystem_cache &
                    BIOS_DISK_CACHE_BACKUP_FSINFO) != 0u &&
                   lba == cache_backup_fsinfo_lba) {
            cached_address = BIOS_DISK_BACKUP_FSINFO_ADDRESS;
        }
        if (cached_address != 0u) {
            volatile const uint8_t *boot_sector =
                (volatile const uint8_t *)cached_address;
            for (uint32_t index = 0u; index < BIOS_DISK_SECTOR_SIZE;
                 ++index) {
                buffer[index] = boot_sector[index];
            }
            return 1;
        }
    }
    if (buffer == 0) {
        return 0;
    }
    if (first_runtime_read_reported == 0u) {
        first_runtime_read_reported = 1u;
        console_write(runtime_chs_enabled != 0u
                          ? "Storage: BIOS CHS read LBA "
                          : "Storage: BIOS EDD read LBA ");
        console_write_u32(lba);
        console_write(" started...");
    }
    int succeeded = transfer_sector(lba, BIOS_DISK_OPERATION_READ);
    if (first_runtime_read_reported == 1u) {
        first_runtime_read_reported = 2u;
        console_write(succeeded
                          ? " returned OK.\n"
                          : " failed.\n");
    }
    if (!succeeded) {
        return 0;
    }
    volatile const uint8_t *source =
        (volatile const uint8_t *)BIOS_DISK_BUFFER_ADDRESS;
    for (uint32_t index = 0u; index < BIOS_DISK_SECTOR_SIZE; ++index) {
        buffer[index] = source[index];
    }
    return 1;
}

int bios_disk_write_sector(uint32_t lba, const uint8_t *buffer)
{
    if (buffer == 0) {
        return 0;
    }
    if (first_write_reported == 0u) {
        first_write_reported = 1u;
        console_write("Storage: first BIOS disk write started...");
    }
    volatile uint8_t *destination =
        (volatile uint8_t *)BIOS_DISK_BUFFER_ADDRESS;
    for (uint32_t index = 0u; index < BIOS_DISK_SECTOR_SIZE; ++index) {
        destination[index] = buffer[index];
    }
    int succeeded = transfer_sector(lba, BIOS_DISK_OPERATION_WRITE);
    if (first_write_reported == 1u) {
        first_write_reported = 2u;
        console_write(succeeded
                          ? " returned OK.\n"
                          : " failed.\n");
    }
    return succeeded;
}
