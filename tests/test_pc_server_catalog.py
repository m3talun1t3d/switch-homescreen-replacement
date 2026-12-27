import sys
import tempfile
import unittest
from pathlib import Path

PC_SERVER_DIR = Path(__file__).resolve().parent.parent / "pc-server"
sys.path.insert(0, str(PC_SERVER_DIR))

import monolith_gui as mg  # noqa: E402


class TestPcServerCatalog(unittest.TestCase):
    def test_classify_base_update_dlc(self):
        kind, base = mg.classify_file("01003D100E9C6000", "The Witcher 3 [01003D100E9C6000][v0].nsz")
        self.assertEqual(kind, "base")
        self.assertEqual(base, "01003D100E9C6000")

        kind, base = mg.classify_file("01003D100E9C6800", "The Witcher 3 [01003D100E9C6800][v458752].nsz")
        self.assertEqual(kind, "update")
        self.assertEqual(base, "01003D100E9C6000")

        kind, base = mg.classify_file("01003D100E9C7001", "The Witcher 3 [DLC][01003D100E9C7001].nsp")
        self.assertEqual(kind, "dlc")
        self.assertEqual(base, "01003D100E9C6000")

    def test_format_bytes_and_duration(self):
        self.assertEqual(mg.format_bytes(512), "512 B")
        self.assertEqual(mg.format_bytes(2048), "2 KB")
        self.assertEqual(mg.format_bytes(5 * 1024 * 1024), "5.0 MB")
        self.assertEqual(mg.format_bytes(2.5 * 1024 ** 3), "2.50 GB")

        self.assertEqual(mg.format_duration(42), "42s")
        self.assertEqual(mg.format_duration(125), "2m 05s")
        self.assertEqual(mg.format_duration(3665), "1h 01m 05s")

    def test_clean_title_and_grouping(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "Mario Kart 8 Deluxe [0100152000022000][v0].nsp").write_bytes(b"PFS0" + b"\x00" * 64)
            (root / "Mario Kart 8 Deluxe [0100152000022800][v196608].nsz").write_bytes(b"PFS0" + b"\x00" * 128)
            (root / "Mario Kart 8 Deluxe [0100152000023001].nsp").write_bytes(b"PFS0" + b"\x00" * 32)

            backend = mg.MonolithBackend()
            backend.cfg["folder"] = str(root)
            catalog = backend.scan_folder()

            self.assertEqual(len(catalog), 1)
            g = catalog[0]
            self.assertEqual(g["baseId"], "0100152000022000")
            self.assertTrue(g["hasBase"])
            self.assertTrue(g["hasUpdate"])
            self.assertEqual(g["updateVersion"], 196608)
            self.assertEqual(g["dlcCount"], 1)


if __name__ == "__main__":
    unittest.main()
