import pathlib
import subprocess
import sys
import tempfile
import unittest

TOOL = pathlib.Path(__file__).parents[1] / "tools" / "mktef.py"


class TefPackagerTests(unittest.TestCase):
    def test_packages_name_icon_and_binary(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            temporary = pathlib.Path(temporary_directory)
            binary = temporary / "program.bin"
            output = temporary / "program.tef"
            binary.write_bytes(b"\xb8\x02\x00\x00\x00\xcd\x80")
            subprocess.run(
                [
                    sys.executable,
                    str(TOOL),
                    "--name",
                    "Demo",
                    "--binary",
                    str(binary),
                    "--icon",
                    "3c7e5a5a7e3c1818",
                    "--output",
                    str(output),
                ],
                check=True,
            )
            package = output.read_bytes()
            self.assertEqual(package[:4], b"TEF\0")
            self.assertEqual(int.from_bytes(package[6:8], "little"), 36)
            self.assertEqual(int.from_bytes(package[20:24], "little"), 0)
            self.assertEqual(package[24:28], b"Demo")
            self.assertEqual(package[28:36], bytes.fromhex("3c7e5a5a7e3c1818"))
            self.assertEqual(package[36:], binary.read_bytes())

    def test_graphical_type_is_stored_in_header(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            temporary = pathlib.Path(temporary_directory)
            binary = temporary / "program.bin"
            output = temporary / "program.tef"
            binary.write_bytes(b"\xcd\x80")
            subprocess.run(
                [
                    sys.executable,
                    str(TOOL),
                    "--name",
                    "Demo",
                    "--binary",
                    str(binary),
                    "--type",
                    "graphical",
                    "--output",
                    str(output),
                ],
                check=True,
            )
            self.assertEqual(
                int.from_bytes(output.read_bytes()[20:24], "little"),
                1,
            )

    def test_accepts_binary_at_10_mib_limit(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            temporary = pathlib.Path(temporary_directory)
            binary = temporary / "program.bin"
            output = temporary / "program.tef"
            binary.write_bytes(b"\x90" * (10 * 1024 * 1024))
            subprocess.run(
                [
                    sys.executable,
                    str(TOOL),
                    "--name",
                    "Large",
                    "--binary",
                    str(binary),
                    "--output",
                    str(output),
                ],
                check=True,
                capture_output=True,
                text=True,
            )
            package = output.read_bytes()
            self.assertEqual(
                int.from_bytes(package[12:16], "little"), 10 * 1024 * 1024
            )
            self.assertEqual(len(package), 24 + 5 + 8 + 10 * 1024 * 1024)

    def test_rejects_binary_above_10_mib_limit(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            temporary = pathlib.Path(temporary_directory)
            binary = temporary / "program.bin"
            output = temporary / "program.tef"
            binary.write_bytes(b"\x90" * (10 * 1024 * 1024 + 1))
            result = subprocess.run(
                [
                    sys.executable,
                    str(TOOL),
                    "--name",
                    "Large",
                    "--binary",
                    str(binary),
                    "--output",
                    str(output),
                ],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                check=False,
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b"1-10485760 bytes", result.stderr)
            self.assertFalse(output.exists())

    def test_rejects_whitespace_in_icon(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            temporary = pathlib.Path(temporary_directory)
            binary = temporary / "program.bin"
            output = temporary / "program.tef"
            binary.write_bytes(b"\xcd\x80")
            result = subprocess.run(
                [
                    sys.executable,
                    str(TOOL),
                    "--name",
                    "Demo",
                    "--binary",
                    str(binary),
                    "--icon",
                    "3c7e5a5a7e3c1818 ",
                    "--output",
                    str(output),
                ],
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                check=False,
            )
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(b"16 hexadecimal digits", result.stderr)
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
