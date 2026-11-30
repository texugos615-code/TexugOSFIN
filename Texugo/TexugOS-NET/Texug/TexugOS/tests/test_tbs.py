import os
import pathlib
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
TOOLS = ROOT / "tools"
SECTOR_SIZE = 512
TBS_SECTORS = 32
TBS_BIN = pathlib.Path(os.environ.get("TEXUGOS_TBS", ROOT / "build" / "tbs.bin"))

sys.path.insert(0, str(TOOLS))
import tbs_cp437  # noqa: E402


class Cp437ConverterTests(unittest.TestCase):
    def test_ascii_is_copied_unchanged(self):
        data, warnings = tbs_cp437.convert("mov ax, 0x0003 # texto\n")
        self.assertEqual(data, b"mov ax, 0x0003 # texto\n")
        self.assertEqual(warnings, [])

    def test_accents_present_in_cp437_become_single_bytes(self):
        data, warnings = tbs_cp437.convert("memória ç é â")
        self.assertEqual(data, "memória ç é â".encode("cp437"))
        self.assertEqual(warnings, [])

    def test_missing_accents_are_stripped_and_box_drawing_is_kept(self):
        data, warnings = tbs_cp437.convert("não ═ ║")
        self.assertEqual(data, b"nao \xcd \xba")
        self.assertEqual(warnings, [])

    def test_unknown_characters_warn(self):
        data, warnings = tbs_cp437.convert("a\u4e2db")
        self.assertEqual(data, b"a?b")
        self.assertEqual(len(warnings), 1)


class TbsBinaryTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not TBS_BIN.exists():
            raise unittest.SkipTest("build/tbs.bin has not been built")
        cls.binary = TBS_BIN.read_bytes()

    def test_fits_in_the_reserved_sectors(self):
        self.assertLessEqual(len(self.binary), TBS_SECTORS * SECTOR_SIZE)

    def test_signature_and_entry_jump(self):
        self.assertEqual(self.binary[4:8], b"TBS2")
        self.assertIn(self.binary[0], (0xEB, 0xE9))

    def test_strings_are_cp437_encoded(self):
        self.assertIn("Teste de memória".encode("cp437"), self.binary)
        self.assertNotIn("memória".encode("utf-8"), self.binary)


class MkimageTbsTests(unittest.TestCase):
    def run_mkimage(self, temp, tbs_bytes):
        boot = temp / "boot.bin"
        payload = temp / "payload.bin"
        tbs = temp / "tbs.bin"
        output = temp / "image.img"
        boot.write_bytes(bytes(510) + b"\x55\xaa")
        payload.write_bytes(b"PAYLOAD")
        tbs.write_bytes(tbs_bytes)
        return subprocess.run(
            [sys.executable, str(TOOLS / "mkimage.py"), str(boot),
             str(payload), str(output), "--tbs", str(tbs)],
            capture_output=True, text=True,
        ), output

    def test_tbs_is_written_at_lba_513(self):
        with tempfile.TemporaryDirectory() as directory:
            temp = pathlib.Path(directory)
            stage2 = b"\xeb\x06\0\0TBS2" + bytes(range(100))
            result, output = self.run_mkimage(temp, stage2)
            self.assertEqual(result.returncode, 0, result.stderr)
            image = output.read_bytes()
        offset = 513 * SECTOR_SIZE
        self.assertEqual(image[offset : offset + len(stage2)], stage2)
        self.assertEqual(image[512:519], b"PAYLOAD")

    def test_tbs_without_signature_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            result, _ = self.run_mkimage(pathlib.Path(directory), b"x" * 64)
        self.assertNotEqual(result.returncode, 0)

    def test_oversized_tbs_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            big = b"\xeb\x06\0\0TBS2" + bytes(TBS_SECTORS * SECTOR_SIZE)
            result, _ = self.run_mkimage(pathlib.Path(directory), big)
        self.assertNotEqual(result.returncode, 0)


if __name__ == "__main__":
    unittest.main()