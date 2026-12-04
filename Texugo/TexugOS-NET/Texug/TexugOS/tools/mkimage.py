#!/usr/bin/env python3
import pathlib
import struct
import sys

SECTOR_SIZE = 512
BOOT_SECTORS = 768
TBS_LBA = BOOT_SECTORS + 1
TBS_SECTORS = 32
IMAGE_SECTORS = 131072
MAX_WINVM_EXE_SIZE = 2 * 1024 * 1024
PARTITION_START = 2048
PARTITION_TYPE_FAT32_LBA = 0x0C
FAT_RESERVED_SECTORS = 32
FAT_COUNT = 2
FAT_ROOT_CLUSTER = 2


def main() -> None:
    if len(sys.argv) < 4:
        raise SystemExit(
            "usage: mkimage.py BOOT_SECTOR PAYLOAD OUTPUT "
            "[--rtl8192se-firmware FILE] [--exe-file FILE] "
            "[--iwad-file FILE] [--tef-file FILE]... [--tbs FILE]"
        )

    boot_path, payload_path, output_path = map(pathlib.Path, sys.argv[1:4])
    boot = boot_path.read_bytes()
    payload = payload_path.read_bytes()
    firmware_path = None
    exe_path = None
    iwad_path = None
    tbs_path = None
    tef_paths = []
    options = sys.argv[4:]
    option_index = 0
    while option_index < len(options):
        if option_index + 1 >= len(options):
            raise SystemExit("image option requires a file path")
        option = options[option_index]
        path = pathlib.Path(options[option_index + 1])
        if option == "--rtl8192se-firmware" and firmware_path is None:
            firmware_path = path
        elif option == "--tbs" and tbs_path is None:
            tbs_path = path
        elif option == "--exe-file" and exe_path is None:
            exe_path = path
        elif option == "--iwad-file" and iwad_path is None:
            iwad_path = path
        elif option == "--tef-file":
            tef_paths.append(path)
        else:
            raise SystemExit(f"unknown or duplicate image option: {option}")
        option_index += 2
    firmware = firmware_path.read_bytes() if firmware_path is not None else b""
    winvm_exe = exe_path.read_bytes() if exe_path is not None else b""
    iwad = iwad_path.read_bytes() if iwad_path is not None else b""
    tbs = tbs_path.read_bytes() if tbs_path is not None else b""
    tef_files = []
    for tef_path in tef_paths:
        tef_file = tef_path.read_bytes()
        if not tef_file:
            raise SystemExit("TEF executable file must not be empty")
        tef_files.append((tef_path, tef_file))

    if len(boot) != SECTOR_SIZE or boot[510:512] != b"\x55\xaa":
        raise SystemExit("boot sector must be exactly 512 bytes and end in 0x55aa")
    if not payload or len(payload) > BOOT_SECTORS * SECTOR_SIZE:
        raise SystemExit(
            f"payload must fit in {BOOT_SECTORS * SECTOR_SIZE} bytes"
        )
    if tbs_path is not None:
        if not tbs or len(tbs) > TBS_SECTORS * SECTOR_SIZE:
            raise SystemExit(
                f"TBS stage 2 must fit in {TBS_SECTORS * SECTOR_SIZE} bytes"
            )
        if tbs[4:8] != b"TBS2":
            raise SystemExit("TBS stage 2 must carry the TBS2 signature at +4")
    if len(firmware) > 90000:
        raise SystemExit("RTL8192SE firmware must not exceed 90000 bytes")
    if firmware_path is not None and not firmware:
        raise SystemExit("RTL8192SE firmware file must not be empty")
    if exe_path is not None:
        if not winvm_exe or len(winvm_exe) > MAX_WINVM_EXE_SIZE:
            raise SystemExit("WinVM executable must be between 1 byte and 2 MiB")
        if (
            len(winvm_exe) < 0x5C
            or winvm_exe[:2] != b"MZ"
            or struct.unpack_from("<I", winvm_exe, 0x3C)[0] > len(winvm_exe) - 26
        ):
            raise SystemExit("WinVM executable must be a valid PE32 x86 file")
        pe_offset = struct.unpack_from("<I", winvm_exe, 0x3C)[0]
        if (
            winvm_exe[pe_offset : pe_offset + 4] != b"PE\0\0"
            or struct.unpack_from("<H", winvm_exe, pe_offset + 4)[0] != 0x014C
            or struct.unpack_from("<H", winvm_exe, pe_offset + 24)[0] != 0x010B
        ):
            raise SystemExit("WinVM executable must be a valid PE32 x86 file")
    if iwad_path is not None:
        if (
            len(iwad) < 12
            or iwad[:4] not in (b"IWAD", b"PWAD")
        ):
            raise SystemExit("Doom WAD must have an IWAD or PWAD header")
        lump_count, directory_offset = struct.unpack_from("<II", iwad, 4)
        if (
            directory_offset > len(iwad)
            or lump_count > (len(iwad) - directory_offset) // 16
        ):
            raise SystemExit("Doom WAD has an invalid lump directory")
    partition_sectors = IMAGE_SECTORS - PARTITION_START
    firmware_cluster_count = (
        (len(firmware) + SECTOR_SIZE - 1) // SECTOR_SIZE
    )
    tef_cluster_count = sum(
        (len(tef_file) + SECTOR_SIZE - 1) // SECTOR_SIZE
        for _, tef_file in tef_files
    )
    exe_cluster_count = (
        (len(winvm_exe) + SECTOR_SIZE - 1) // SECTOR_SIZE
    )
    iwad_cluster_count = (
        (len(iwad) + SECTOR_SIZE - 1) // SECTOR_SIZE
    )
    allocated_file_clusters = (
        firmware_cluster_count
        + tef_cluster_count
        + exe_cluster_count
        + iwad_cluster_count
    )
    fat_sectors = 1
    while True:
        cluster_count = (
            partition_sectors - FAT_RESERVED_SECTORS - FAT_COUNT * fat_sectors
        )
        required_fat_sectors = (
            (cluster_count + 2) * 4 + SECTOR_SIZE - 1
        ) // SECTOR_SIZE
        if required_fat_sectors == fat_sectors:
            break
        fat_sectors = required_fat_sectors

    image = bytearray(IMAGE_SECTORS * SECTOR_SIZE)
    image[:SECTOR_SIZE] = boot
    start = SECTOR_SIZE
    image[start : start + len(payload)] = payload
    if tbs:
        tbs_start = TBS_LBA * SECTOR_SIZE
        image[tbs_start : tbs_start + len(tbs)] = tbs

    partition_entry = (
        b"\x80\xfe\xff\xff"
        + bytes((PARTITION_TYPE_FAT32_LBA,))
        + b"\xfe\xff\xff"
        + struct.pack("<II", PARTITION_START, partition_sectors)
    )
    image[446:462] = partition_entry

    boot_sector = bytearray(SECTOR_SIZE)
    boot_sector[0:3] = b"\xeb\x58\x90"
    boot_sector[3:11] = b"TEXUGOS "
    struct.pack_into("<H", boot_sector, 11, SECTOR_SIZE)
    boot_sector[13] = 1
    struct.pack_into("<H", boot_sector, 14, FAT_RESERVED_SECTORS)
    boot_sector[16] = FAT_COUNT
    boot_sector[21] = 0xF8
    struct.pack_into("<H", boot_sector, 24, 63)
    struct.pack_into("<H", boot_sector, 26, 255)
    struct.pack_into("<I", boot_sector, 28, PARTITION_START)
    struct.pack_into("<I", boot_sector, 32, partition_sectors)
    struct.pack_into("<I", boot_sector, 36, fat_sectors)
    struct.pack_into("<I", boot_sector, 44, FAT_ROOT_CLUSTER)
    struct.pack_into("<H", boot_sector, 48, 1)
    struct.pack_into("<H", boot_sector, 50, 6)
    boot_sector[64] = 0x80
    boot_sector[66] = 0x29
    struct.pack_into("<I", boot_sector, 67, 0x54455847)
    boot_sector[71:82] = b"TEXUGOS    "
    boot_sector[82:90] = b"FAT32   "
    boot_sector[510:512] = b"\x55\xaa"
    volume_start = PARTITION_START * SECTOR_SIZE
    image[volume_start : volume_start + SECTOR_SIZE] = boot_sector
    image[volume_start + 6 * SECTOR_SIZE : volume_start + 7 * SECTOR_SIZE] = (
        boot_sector
    )

    fs_info = bytearray(SECTOR_SIZE)
    struct.pack_into("<I", fs_info, 0, 0x41615252)
    struct.pack_into("<I", fs_info, 484, 0x61417272)
    struct.pack_into(
        "<I", fs_info, 488, cluster_count - 1 - allocated_file_clusters
    )
    struct.pack_into("<I", fs_info, 492, 3 + allocated_file_clusters)
    struct.pack_into("<I", fs_info, 508, 0xAA550000)
    image[volume_start + SECTOR_SIZE : volume_start + 2 * SECTOR_SIZE] = fs_info
    image[volume_start + 7 * SECTOR_SIZE : volume_start + 8 * SECTOR_SIZE] = fs_info

    fat = bytearray(fat_sectors * SECTOR_SIZE)
    struct.pack_into("<III", fat, 0, 0x0FFFFFF8, 0xFFFFFFFF, 0x0FFFFFFF)
    fat_start = PARTITION_START + FAT_RESERVED_SECTORS
    fat_bytes = fat_sectors * SECTOR_SIZE
    if allocated_file_clusters + FAT_ROOT_CLUSTER >= cluster_count + 2:
        raise SystemExit("embedded files do not fit in the FAT32 volume")

    data_start = PARTITION_START + FAT_RESERVED_SECTORS + FAT_COUNT * fat_sectors
    root_offset = data_start * SECTOR_SIZE
    first_cluster = 3
    root_slot = 0
    embedded_files = []
    if firmware:
        embedded_files.append((b"RTL8192 BIN", firmware))
    if winvm_exe:
        embedded_files.append((b"DOOM    EXE", winvm_exe))
    if iwad:
        embedded_files.append((b"DOOM1   WAD", iwad))
    for tef_path, tef_file in tef_files:
        stem = tef_path.stem.upper()
        stem = "".join(character if character.isalnum() else "_" for character in stem)
        stem = stem[:8].ljust(8, " ")
        short_name = (stem + "TEF").encode("ascii")
        short_name = short_name.ljust(11, b" ")
        embedded_files.append((short_name, tef_file))

    for short_name, contents in embedded_files:
        file_cluster_count = (
            len(contents) + SECTOR_SIZE - 1
        ) // SECTOR_SIZE
        entry = bytearray(32)
        entry[0:11] = short_name
        entry[11] = 0x20
        struct.pack_into("<H", entry, 26, first_cluster)
        struct.pack_into("<I", entry, 28, len(contents))
        entry_offset = root_offset + root_slot * len(entry)
        image[entry_offset : entry_offset + len(entry)] = entry
        root_slot += 1

        for index in range(file_cluster_count):
            cluster = first_cluster + index
            next_cluster = (
                cluster + 1
                if index + 1 < file_cluster_count
                else 0x0FFFFFFF
            )
            struct.pack_into("<I", fat, cluster * 4, next_cluster)
            source_start = index * SECTOR_SIZE
            chunk = contents[source_start : source_start + SECTOR_SIZE]
            data_sector = data_start + cluster - FAT_ROOT_CLUSTER
            data_offset = data_sector * SECTOR_SIZE
            image[data_offset : data_offset + len(chunk)] = chunk
        first_cluster += file_cluster_count

    fat_offset = fat_start * SECTOR_SIZE
    image[fat_offset : fat_offset + fat_bytes] = fat
    second_fat_offset = (fat_start + fat_sectors) * SECTOR_SIZE
    image[second_fat_offset : second_fat_offset + fat_bytes] = fat

    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_bytes(image)


if __name__ == "__main__":
    main()