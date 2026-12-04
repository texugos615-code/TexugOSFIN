import os
import pathlib
import struct
import subprocess
import sys
import tempfile
import unittest

IMAGE_PATH = pathlib.Path(os.environ.get("TEXUGOS_IMAGE", "build/texugos.img"))
SECTOR_SIZE = 512
PARTITION_START = 2048
BOOT_PAYLOAD_SECTORS = 768
BOOT_READ_CHUNK_SECTORS = 32
TBS_LBA = BOOT_PAYLOAD_SECTORS + 1
TBS_SECTORS = 32


class BootImageTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.image = IMAGE_PATH.read_bytes()

    def test_raw_disk_image_has_expected_size_and_signature(self):
        self.assertEqual(len(self.image), 131072 * SECTOR_SIZE)
        self.assertEqual(self.image[510:512], b"\x55\xaa")

    def test_image_contains_fat32_lba_partition(self):
        partition_type = self.image[450]
        self.assertEqual(self.image[446], 0x80)
        start_sector, sector_count = struct.unpack_from("<II", self.image, 454)
        self.assertEqual(partition_type, 0x0C)
        self.assertEqual(start_sector, 2048)
        self.assertEqual(sector_count, 131072 - start_sector)

        volume = start_sector * SECTOR_SIZE
        self.assertEqual(self.image[volume + 82 : volume + 90], b"FAT32   ")
        self.assertEqual(self.image[volume + 510 : volume + 512], b"\x55\xaa")

        reserved_sectors = struct.unpack_from("<H", self.image, volume + 14)[0]
        fat_count = self.image[volume + 16]
        fat_size = struct.unpack_from("<I", self.image, volume + 36)[0]
        root_cluster = struct.unpack_from("<I", self.image, volume + 44)[0]
        first_fat = volume + reserved_sectors * SECTOR_SIZE
        self.assertEqual(struct.unpack_from("<I", self.image, first_fat + 8)[0], 0x0FFFFFFF)
        self.assertEqual(fat_count, 2)
        self.assertEqual(root_cluster, 2)
        self.assertGreater(fat_size, 0)

    def test_boot_sector_loads_tbs_and_falls_back_to_payload(self):
        packet = self.image[:SECTOR_SIZE]
        self.assertIn(b"TexugOS: BIOS boot", packet)
        self.assertIn(b"TexugOS: payload read failed", packet)
        self.assertIn(struct.pack("<H", BOOT_READ_CHUNK_SECTORS), packet)
        self.assertIn(struct.pack("<H", TBS_LBA), packet)

    def test_tbs_stage2_is_installed_after_the_payload(self):
        start = TBS_LBA * SECTOR_SIZE
        stage2 = self.image[start : start + TBS_SECTORS * SECTOR_SIZE]
        self.assertEqual(stage2[4:8], b"TBS2")
        self.assertIn(b"TBS - TexugOS Boot System", stage2)
        self.assertIn(struct.pack("<I", 0x31534254), stage2)  # "TBS1"
        self.assertIn(b"Linha de comando", stage2)

    def test_payload_contains_boot_handoff_and_e820_messages(self):
        payload = self.image[
            SECTOR_SIZE : (BOOT_PAYLOAD_SECTORS + 1) * SECTOR_SIZE
        ]
        self.assertIn(b"TexugOS: collecting E820 memory map", payload)
        self.assertIn(b"TexugOS: E820 memory map failed", payload)
        self.assertIn(b"Kernel subsystems active (partial).", payload)
        self.assertIn(struct.pack("<I", 0x54455847), payload)

    def test_optional_rtl8192se_firmware_is_added_to_fat32(self):
        firmware = bytes(index % 251 for index in range(1200))
        with tempfile.TemporaryDirectory(prefix="texugos-firmware-image-") as directory:
            temp = pathlib.Path(directory)
            boot_path = temp / "boot.bin"
            payload_path = temp / "payload.bin"
            firmware_path = temp / "rtl8192sefw.bin"
            output_path = temp / "image.img"
            boot_path.write_bytes(self.image[:SECTOR_SIZE])
            payload_path.write_bytes(
                self.image[
                    SECTOR_SIZE : (BOOT_PAYLOAD_SECTORS + 1) * SECTOR_SIZE
                ]
            )
            firmware_path.write_bytes(firmware)
            subprocess.run(
                [
                    sys.executable,
                    str(pathlib.Path(__file__).parents[1] / "tools" / "mkimage.py"),
                    str(boot_path),
                    str(payload_path),
                    str(output_path),
                    "--rtl8192se-firmware",
                    str(firmware_path),
                ],
                check=True,
                capture_output=True,
                text=True,
            )

            image = output_path.read_bytes()
        volume_start = 2048 * SECTOR_SIZE
        reserved_sectors = struct.unpack_from("<H", image, volume_start + 14)[0]
        fat_count = image[volume_start + 16]
        fat_sectors = struct.unpack_from("<I", image, volume_start + 36)[0]
        cluster_count = (
            131072 - 2048 - reserved_sectors - fat_count * fat_sectors
        )
        data_start = 2048 + reserved_sectors + fat_count * fat_sectors
        root_offset = data_start * SECTOR_SIZE
        entry = image[root_offset : root_offset + 32]
        self.assertEqual(entry[:11], b"RTL8192 BIN")
        self.assertEqual(struct.unpack_from("<I", entry, 28)[0], len(firmware))

        cluster = struct.unpack_from("<H", entry, 26)[0]
        first_fat = (2048 + reserved_sectors) * SECTOR_SIZE
        stored = bytearray()
        seen = set()
        while cluster < 0x0FFFFFF8:
            self.assertGreaterEqual(cluster, 3)
            self.assertLess(cluster, cluster_count + 2)
            self.assertNotIn(cluster, seen)
            seen.add(cluster)
            data_sector = data_start + cluster - 2
            data_offset = data_sector * SECTOR_SIZE
            stored.extend(image[data_offset : data_offset + SECTOR_SIZE])
            cluster = struct.unpack_from("<I", image, first_fat + cluster * 4)[0]
        self.assertEqual(bytes(stored[: len(firmware)]), firmware)
        fs_info_offset = volume_start + SECTOR_SIZE
        free_clusters = struct.unpack_from("<I", image, fs_info_offset + 488)[0]
        self.assertEqual(free_clusters, cluster_count - 1 - len(seen))

    def test_tef_sample_is_added_to_fat32(self):
        executable = b"TEF\0" + bytes(range(60))
        with tempfile.TemporaryDirectory(prefix="texugos-tef-image-") as directory:
            temp = pathlib.Path(directory)
            boot_path = temp / "boot.bin"
            payload_path = temp / "payload.bin"
            tef_path = temp / "hello.tef"
            output_path = temp / "image.img"
            boot_path.write_bytes(self.image[:SECTOR_SIZE])
            payload_path.write_bytes(
                self.image[
                    SECTOR_SIZE : (BOOT_PAYLOAD_SECTORS + 1) * SECTOR_SIZE
                ]
            )
            tef_path.write_bytes(executable)
            subprocess.run(
                [
                    sys.executable,
                    str(pathlib.Path(__file__).parents[1] / "tools" / "mkimage.py"),
                    str(boot_path),
                    str(payload_path),
                    str(output_path),
                    "--tef-file",
                    str(tef_path),
                ],
                check=True,
                capture_output=True,
                text=True,
            )

            image = output_path.read_bytes()
        volume_start = 2048 * SECTOR_SIZE
        reserved_sectors = struct.unpack_from("<H", image, volume_start + 14)[0]
        fat_count = image[volume_start + 16]
        fat_sectors = struct.unpack_from("<I", image, volume_start + 36)[0]
        data_start = 2048 + reserved_sectors + fat_count * fat_sectors
        root_offset = data_start * SECTOR_SIZE
        entry = image[root_offset : root_offset + 32]
        self.assertEqual(entry[:11], b"HELLO   TEF")
        self.assertEqual(struct.unpack_from("<I", entry, 28)[0], len(executable))

        cluster = struct.unpack_from("<H", entry, 26)[0]
        first_fat = (2048 + reserved_sectors) * SECTOR_SIZE
        data_offset = (data_start + cluster - 2) * SECTOR_SIZE
        stored = image[data_offset : data_offset + len(executable)]
        self.assertEqual(stored, executable)

    def test_winvm_pe_executable_is_added_as_doom_exe(self):
        executable = bytearray(512)
        executable[:2] = b"MZ"
        struct.pack_into("<I", executable, 0x3C, 0x40)
        executable[0x40:0x44] = b"PE\0\0"
        struct.pack_into("<H", executable, 0x44, 0x014C)
        struct.pack_into("<H", executable, 0x58, 0x010B)
        with tempfile.TemporaryDirectory(prefix="texugos-winvm-image-") as directory:
            temp = pathlib.Path(directory)
            boot_path = temp / "boot.bin"
            payload_path = temp / "payload.bin"
            exe_path = temp / "doomgeneric.exe"
            output_path = temp / "image.img"
            boot_path.write_bytes(self.image[:SECTOR_SIZE])
            payload_path.write_bytes(
                self.image[
                    SECTOR_SIZE : (BOOT_PAYLOAD_SECTORS + 1) * SECTOR_SIZE
                ]
            )
            exe_path.write_bytes(executable)
            subprocess.run(
                [
                    sys.executable,
                    str(pathlib.Path(__file__).parents[1] / "tools" / "mkimage.py"),
                    str(boot_path),
                    str(payload_path),
                    str(output_path),
                    "--exe-file",
                    str(exe_path),
                ],
                check=True,
                capture_output=True,
                text=True,
            )

            image = output_path.read_bytes()
        volume_start = 2048 * SECTOR_SIZE
        reserved_sectors = struct.unpack_from("<H", image, volume_start + 14)[0]
        fat_count = image[volume_start + 16]
        fat_sectors = struct.unpack_from("<I", image, volume_start + 36)[0]
        data_start = 2048 + reserved_sectors + fat_count * fat_sectors
        root_offset = data_start * SECTOR_SIZE
        entry = image[root_offset : root_offset + 32]
        self.assertEqual(entry[:11], b"DOOM    EXE")
        self.assertEqual(struct.unpack_from("<I", entry, 28)[0], len(executable))

        cluster = struct.unpack_from("<H", entry, 26)[0]
        data_offset = (data_start + cluster - 2) * SECTOR_SIZE
        self.assertEqual(image[data_offset : data_offset + len(executable)],
                         executable)

    def test_doom_iwad_is_added_to_fat32_root(self):
        wad = bytearray(b"IWAD" + struct.pack("<II", 1, 12) + bytes(512))
        wad.extend(bytes(600))
        with tempfile.TemporaryDirectory(prefix="texugos-iwad-image-") as directory:
            temp = pathlib.Path(directory)
            boot_path = temp / "boot.bin"
            payload_path = temp / "payload.bin"
            wad_path = temp / "DOOM1.WAD"
            output_path = temp / "image.img"
            boot_path.write_bytes(self.image[:SECTOR_SIZE])
            payload_path.write_bytes(
                self.image[
                    SECTOR_SIZE : (BOOT_PAYLOAD_SECTORS + 1) * SECTOR_SIZE
                ]
            )
            wad_path.write_bytes(wad)
            subprocess.run(
                [
                    sys.executable,
                    str(pathlib.Path(__file__).parents[1] / "tools" / "mkimage.py"),
                    str(boot_path),
                    str(payload_path),
                    str(output_path),
                    "--iwad-file",
                    str(wad_path),
                ],
                check=True,
                capture_output=True,
                text=True,
            )

            image = output_path.read_bytes()
        volume_start = PARTITION_START * SECTOR_SIZE
        reserved_sectors = struct.unpack_from("<H", image, volume_start + 14)[0]
        fat_sectors = struct.unpack_from("<I", image, volume_start + 36)[0]
        data_start = PARTITION_START + reserved_sectors + 2 * fat_sectors
        root_offset = data_start * SECTOR_SIZE
        entry = image[root_offset : root_offset + 32]
        self.assertEqual(entry[:11], b"DOOM1   WAD")
        self.assertEqual(struct.unpack_from("<I", entry, 28)[0], len(wad))

        cluster = struct.unpack_from("<H", entry, 26)[0]
        first_fat = (PARTITION_START + reserved_sectors) * SECTOR_SIZE
        stored = bytearray()
        while cluster < 0x0FFFFFF8:
            data_offset = (data_start + cluster - 2) * SECTOR_SIZE
            stored.extend(image[data_offset : data_offset + SECTOR_SIZE])
            cluster = struct.unpack_from("<I", image, first_fat + cluster * 4)[0]
        self.assertEqual(bytes(stored[: len(wad)]), bytes(wad))

    def test_image_builder_rejects_invalid_wad_header(self):
        with tempfile.TemporaryDirectory(prefix="texugos-invalid-iwad-") as directory:
            temp = pathlib.Path(directory)
            boot_path = temp / "boot.bin"
            payload_path = temp / "payload.bin"
            wad_path = temp / "DOOM1.WAD"
            output_path = temp / "image.img"
            boot_path.write_bytes(bytes(510) + b"\x55\xaa")
            payload_path.write_bytes(b"payload")
            wad_path.write_bytes(b"not a wad")
            result = subprocess.run(
                [
                    sys.executable,
                    str(pathlib.Path(__file__).parents[1] / "tools" / "mkimage.py"),
                    str(boot_path),
                    str(payload_path),
                    str(output_path),
                    "--iwad-file",
                    str(wad_path),
                ],
                capture_output=True,
                text=True,
            )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("IWAD or PWAD header", result.stderr)

    def test_winvm_rejects_non_pe_executable(self):
        with tempfile.TemporaryDirectory(prefix="texugos-invalid-winvm-") as directory:
            temp = pathlib.Path(directory)
            boot_path = temp / "boot.bin"
            payload_path = temp / "payload.bin"
            exe_path = temp / "not-pe.exe"
            output_path = temp / "image.img"
            boot_path.write_bytes(bytes(510) + b"\x55\xaa")
            payload_path.write_bytes(b"payload")
            exe_path.write_bytes(b"not a PE executable")
            result = subprocess.run(
                [
                    sys.executable,
                    str(pathlib.Path(__file__).parents[1] / "tools" / "mkimage.py"),
                    str(boot_path),
                    str(payload_path),
                    str(output_path),
                    "--exe-file",
                    str(exe_path),
                ],
                capture_output=True,
                text=True,
            )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("PE32 x86", result.stderr)

    def test_multiple_tef_apps_are_added_to_fat32(self):
        with tempfile.TemporaryDirectory(prefix="texugos-tef-apps-") as directory:
            temp = pathlib.Path(directory)
            boot_path = temp / "boot.bin"
            payload_path = temp / "payload.bin"
            output_path = temp / "image.img"
            boot_path.write_bytes(self.image[:SECTOR_SIZE])
            payload_path.write_bytes(
                self.image[
                    SECTOR_SIZE : (BOOT_PAYLOAD_SECTORS + 1) * SECTOR_SIZE
                ]
            )
            command = [
                sys.executable,
                str(pathlib.Path(__file__).parents[1] / "tools" / "mkimage.py"),
                str(boot_path),
                str(payload_path),
                str(output_path),
            ]
            names = ("hello", "arena", "snake", "tetris", "paint", "terminal")
            for name in names:
                tef_path = temp / f"{name}.tef"
                tef_path.write_bytes(b"TEF\0" + bytes(range(60)))
                command.extend(["--tef-file", str(tef_path)])
            subprocess.run(command, check=True, capture_output=True, text=True)

            image = output_path.read_bytes()
        volume_start = 2048 * SECTOR_SIZE
        reserved_sectors = struct.unpack_from("<H", image, volume_start + 14)[0]
        fat_count = image[volume_start + 16]
        fat_sectors = struct.unpack_from("<I", image, volume_start + 36)[0]
        data_start = 2048 + reserved_sectors + fat_count * fat_sectors
        root_offset = data_start * SECTOR_SIZE
        entries = [
            image[root_offset + index * 32 : root_offset + (index + 1) * 32]
            for index in range(len(names))
        ]
        expected_names = [
            b"HELLO   TEF",
            b"ARENA   TEF",
            b"SNAKE   TEF",
            b"TETRIS  TEF",
            b"PAINT   TEF",
            b"TERMINALTEF",
        ]
        self.assertEqual([entry[:11] for entry in entries], expected_names)

    def test_graphical_game_tefs_are_in_fat32_root(self):
        volume_start = 2048 * SECTOR_SIZE
        reserved_sectors = struct.unpack_from(
            "<H", self.image, volume_start + 14
        )[0]
        fat_count = self.image[volume_start + 16]
        fat_sectors = struct.unpack_from("<I", self.image, volume_start + 36)[0]
        data_start = 2048 + reserved_sectors + fat_count * fat_sectors
        root_offset = data_start * SECTOR_SIZE
        entries = {
            entry[:11]: entry
            for entry in (
                self.image[root_offset + index * 32 : root_offset + (index + 1) * 32]
                for index in range(16)
            )
            if entry[0] not in (0, 0xE5)
        }

        for short_name in (b"ARENA   TEF", b"SNAKE   TEF", b"TETRIS  TEF"):
            with self.subTest(short_name=short_name):
                entry = entries[short_name]
                cluster = struct.unpack_from("<H", entry, 26)[0]
                size = struct.unpack_from("<I", entry, 28)[0]
                data_offset = (data_start + cluster - 2) * SECTOR_SIZE
                executable = self.image[data_offset : data_offset + size]
                self.assertEqual(executable[:4], b"TEF\0")
                self.assertEqual(struct.unpack_from("<I", executable, 20)[0], 1)


if __name__ == "__main__":
    unittest.main()