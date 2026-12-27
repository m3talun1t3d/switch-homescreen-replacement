import socket
import sys
import tempfile
import unittest
from pathlib import Path

import requests

PC_SERVER_DIR = Path(__file__).resolve().parent.parent / "pc-server"
sys.path.insert(0, str(PC_SERVER_DIR))

import monolith_gui as mg  # noqa: E402


def pick_free_port() -> int:
    with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as s:
        s.bind(("127.0.0.1", 0))
        return s.getsockname()[1]


class TestPcServerHttp(unittest.TestCase):
    def setUp(self):
        self.tmpdir = tempfile.TemporaryDirectory()
        self.root = Path(self.tmpdir.name)
        self.sample_file = self.root / "Test Game [0100000000010000][v0].nsp"
        self.sample_data = bytes(range(256)) * 16
        self.sample_file.write_bytes(self.sample_data)

        self.logs = []
        self.backend = mg.MonolithBackend(on_log=self.logs.append)
        self.backend.cfg["folder"] = str(self.root)
        self.port = pick_free_port()
        self.backend.cfg["port"] = self.port
        self.backend.scan_folder()
        ok, msg = self.backend.start_server()
        self.assertTrue(ok, msg)
        self.base = f"http://127.0.0.1:{self.port}"

    def tearDown(self):
        self.backend.stop_server()
        self.tmpdir.cleanup()

    def test_health_and_catalog(self):
        r = requests.get(f"{self.base}/health", timeout=5)
        self.assertEqual(r.status_code, 200)
        body = r.json()
        self.assertEqual(body["status"], "online")
        self.assertEqual(body["games"], 1)

        cat = requests.get(f"{self.base}/api/catalog.json", timeout=5).json()
        self.assertEqual(cat["count"], 1)
        self.assertEqual(cat["games"][0]["baseId"], "0100000000010000")

    def test_http_range_download(self):
        cat = requests.get(f"{self.base}/api/catalog.json", timeout=5).json()
        url_path = cat["games"][0]["files"][0]["url"]
        r = requests.get(f"{self.base}{url_path}", headers={"Range": "bytes=100-199"}, timeout=5)
        self.assertEqual(r.status_code, 206)
        self.assertEqual(len(r.content), 100)
        self.assertEqual(r.content, self.sample_data[100:200])

    def test_install_status_telemetry_lifecycle(self):
        r1 = requests.post(
            f"{self.base}/api/install-status",
            json={"event": "start", "jobId": "job-1", "title": "Test Game", "progress": 1.0, "totalBytes": 4096},
            timeout=5,
        )
        self.assertEqual(r1.status_code, 200)
        self.assertEqual(self.backend.get_install_state()["status"], "installing")

        requests.post(
            f"{self.base}/api/install-status",
            json={
                "event": "progress",
                "jobId": "job-1",
                "title": "Test Game",
                "progress": 50.0,
                "speedMBs": 12.5,
                "doneBytes": 2048,
                "totalBytes": 4096,
            },
            timeout=5,
        )
        st = self.backend.get_install_state()
        self.assertAlmostEqual(st["progress"], 50.0)
        self.assertAlmostEqual(st["speedMBs"], 12.5)

        requests.post(
            f"{self.base}/api/install-status",
            json={"event": "done", "jobId": "job-1", "title": "Test Game", "progress": 100.0, "totalBytes": 4096},
            timeout=5,
        )
        self.assertEqual(self.backend.get_install_state()["status"], "done")

        self.backend.dismiss_install_status()
        self.assertEqual(self.backend.get_install_state()["status"], "idle")

        requests.post(
            f"{self.base}/api/install-status",
            json={"event": "failed", "jobId": "job-2", "title": "Broken", "progress": 10.0, "error": "Disk full"},
            timeout=5,
        )
        fail_st = self.backend.get_install_state()
        self.assertEqual(fail_st["status"], "failed")
        self.assertEqual(fail_st["error"], "Disk full")


if __name__ == "__main__":
    unittest.main()
