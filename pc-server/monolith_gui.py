#!/usr/bin/env python3
"""
Monolith NX - PC Game Server & TitleDB Proxy (Windows Desktop GUI)
Serves grouped Switch titles (.nsp/.nsz/.xci/.xcz) with HTTP Range streaming,
multi-region US/GB/AU TitleDB metadata, and optimized HD banners/box art over LAN.
"""

from concurrent.futures import ThreadPoolExecutor, as_completed
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from io import BytesIO
from pathlib import Path
from urllib.parse import parse_qs, quote, unquote, urlparse
import json
import os
import queue
import re
import socket
import struct
import subprocess
import sys
import threading
import time

import customtkinter as ctk
from PIL import Image, ImageDraw
import pystray
import requests
from tkinter import filedialog

try:
    import winreg
except ImportError:
    winreg = None


APP_NAME = "Monolith NX PC Server"
APP_VERSION = "1.1.0"
SUPPORTED_EXTS = {".nsp", ".nsz", ".xci", ".xcz"}
TID_REGEX = re.compile(r"(0100[0-9A-Fa-f]{12})")
VER_REGEX = re.compile(r"\[v(\d+)\]", re.IGNORECASE)

TITLEDB_SOURCES = [
    ("US", "titledb_us.json", "https://raw.githubusercontent.com/blawar/titledb/master/US.en.json"),
    ("GB", "titledb_gb.json", "https://raw.githubusercontent.com/blawar/titledb/master/GB.en.json"),
    ("AU", "titledb_au.json", "https://raw.githubusercontent.com/blawar/titledb/master/AU.en.json"),
]
TITLEDB_MAX_AGE_SEC = 7 * 24 * 60 * 60


def get_bundle_dir() -> Path:
    if getattr(sys, "frozen", False) and hasattr(sys, "_MEIPASS"):
        return Path(sys._MEIPASS)
    return Path(__file__).resolve().parent


def get_exe_dir() -> Path:
    if getattr(sys, "frozen", False):
        return Path(sys.executable).resolve().parent
    return Path(__file__).resolve().parent


def get_data_dir() -> Path:
    """
    When installed as a Windows app, persist config & cache in %LOCALAPPDATA%\\MonolithNXServer
    so upgrades never wipe settings or artwork cache.
    In dev/portable mode (when config.json already sits next to the script/EXE), use that folder.
    """
    exe_dir = get_exe_dir()
    low = str(exe_dir).lower()
    is_installed = ("program files" in low) or ("appdata\\local\\programs" in low) or ("windowsapps" in low)
    if not is_installed and (exe_dir / "config.json").exists():
        return exe_dir
    if not getattr(sys, "frozen", False):
        return exe_dir
    base = Path(os.environ.get("LOCALAPPDATA", Path.home())) / "MonolithNXServer"
    base.mkdir(parents=True, exist_ok=True)
    return base


def get_lan_ip() -> str:
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.connect(("8.8.8.8", 80))
            ip = s.getsockname()[0]
            if ip and not ip.startswith("127."):
                return ip
    except OSError:
        pass
    try:
        ip = socket.gethostbyname(socket.gethostname())
        if ip:
            return ip
    except OSError:
        pass
    return "127.0.0.1"


def normalize_lookup_name(name: str) -> str:
    if not name:
        return ""
    s = name.lower()
    s = re.sub(r"[™®©]", "", s)
    s = re.sub(r"[—–\-:|•·/\\.,!?'\"()\[\]]+", " ", s)
    return re.sub(r"\s+", " ", s).strip()


def strip_edition_suffix(norm: str) -> str:
    s = re.sub(
        r"\b(complete|definitive|deluxe|ultimate|goty|game of the year|standard|special|anniversary|remastered|hd|switch)\s*(edition|version|collection)?\b",
        " ",
        norm,
    )
    return re.sub(r"\s+", " ", s).strip()


def clean_description(text, intro) -> str:
    src = text.strip() if isinstance(text, str) and text.strip() else ""
    if not src and isinstance(intro, str) and intro.strip():
        src = intro.strip()
    if not src:
        return ""
    src = re.sub(r"\s+", " ", src.replace("\r\n", "\n")).strip()
    if len(src) > 420:
        cut = src.rfind(" ", 0, 415)
        src = src[: (cut if cut > 200 else 415)].strip() + "..."
    return src


def clean_title(filename: str) -> str:
    stem = Path(filename).stem
    stem = re.sub(r"\[[^\]]*\]", " ", stem)
    stem = re.sub(r"\([^)]*\)", " ", stem)
    stem = re.sub(r"\b(UPD|UPDATE|PATCH|DLC|BASE|NSW|NSP|NSZ|XCI|XCZ|v\d+(\.\d+)*)\b", " ", stem, flags=re.IGNORECASE)
    stem = re.sub(r"[_.]+", " ", stem)
    stem = re.sub(r"\s+", " ", stem).strip()
    return stem or filename


def sniff_title_id_from_nsp(filepath: Path) -> str:
    try:
        with filepath.open("rb") as f:
            hdr = f.read(16)
            if len(hdr) < 16 or hdr[:4] != b"PFS0":
                return ""
            count, str_len = struct.unpack("<II", hdr[4:12])
            if count > 512 or str_len > 262144:
                return ""
            f.seek(16 + count * 24)
            raw = f.read(str_len).decode("ascii", errors="ignore")
            for part in raw.split("\0"):
                if part.endswith(".tik") and len(part) >= 20:
                    cand = part[:16].upper()
                    if re.fullmatch(r"0100[0-9A-F]{12}", cand):
                        return cand
    except OSError:
        pass
    return ""


def classify_file(tid: str, filename: str):
    if tid and len(tid) == 16:
        suffix = tid[-3:].upper()
        if suffix == "000":
            return "base", tid
        if suffix == "800":
            return "update", tid[:-3] + "000"
        try:
            val = int(tid, 16)
            base = (val & ~0xFFF) - 0x1000
            return "dlc", f"{base:016X}"
        except ValueError:
            return "dlc", tid
    low = filename.lower()
    if "[upd]" in low or "update" in low or re.search(r"\[v[1-9]\d*\]", filename, re.IGNORECASE):
        return "update", ""
    if "[dlc]" in low or " dlc" in low:
        return "dlc", ""
    return "base", ""


def make_rounded_thumb(img_path: Path, size: int = 44, radius: int = 9) -> Image.Image:
    im = Image.open(img_path).convert("RGBA")
    w, h = im.size
    side = min(w, h)
    left = (w - side) // 2
    top = (h - side) // 2
    im = im.crop((left, top, left + side, top + side)).resize((size, size), Image.LANCZOS)
    mask = Image.new("L", (size, size), 0)
    draw = ImageDraw.Draw(mask)
    draw.rounded_rectangle((0, 0, size - 1, size - 1), radius=radius, fill=255)
    out = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    out.paste(im, (0, 0), mask)
    return out


def format_bytes(num_bytes: float) -> str:
    val = float(max(0, num_bytes))
    if val >= 1024 ** 3:
        return f"{val / (1024 ** 3):.2f} GB"
    if val >= 1024 ** 2:
        return f"{val / (1024 ** 2):.1f} MB"
    if val >= 1024:
        return f"{val / 1024:.0f} KB"
    return f"{int(val)} B"


def format_duration(seconds: float) -> str:
    s = max(0, int(round(seconds)))
    h, rem = divmod(s, 3600)
    m, sec = divmod(rem, 60)
    if h > 0:
        return f"{h}h {m:02d}m {sec:02d}s"
    if m > 0:
        return f"{m}m {sec:02d}s"
    return f"{sec}s"


class MonolithBackend:
    def __init__(self, on_log=None, on_change=None, on_progress=None, on_install_change=None):
        self.data_dir = get_data_dir()
        self.cfg_path = self.data_dir / "config.json"
        self.cache_dir = self.data_dir / "cache"
        self.art_cache_dir = self.cache_dir / "art"
        self.cache_dir.mkdir(parents=True, exist_ok=True)
        self.art_cache_dir.mkdir(parents=True, exist_ok=True)

        self.on_log = on_log or (lambda msg: None)
        self.on_change = on_change or (lambda list_dirty=False: None)
        self.on_progress = on_progress or (lambda text, frac: None)
        self.on_install_change = on_install_change or (lambda: None)

        self.cfg = {
            "folder": str(Path.home() / "SwitchGames"),
            "port": 8099,
            "closeToTray": True,
        }
        self._load_config()

        self._lock = threading.RLock()
        self.catalog = []
        self.title_db = {}
        self.title_name_map = {}
        self.titledb_ready = False
        self.titledb_loading = False
        self.art_prewarming = False

        self._httpd = None
        self._server_thread = None
        self.running = False
        self.last_error = ""
        self.active_transfers = 0

        self.install_state = {
            "status": "idle",        # idle | installing | done | failed | cancelled
            "jobId": "",
            "title": "",
            "stage": "",
            "progress": 0.0,
            "speedMBs": 0.0,
            "doneBytes": 0,
            "totalBytes": 0,
            "error": "",
            "clientIp": "",
            "startedAt": 0.0,
            "updatedAt": 0.0,
            "elapsedSec": 0.0,
            "fromTelemetry": False,
        }
        self._stream_tracker = {
            "name": "",
            "total": 0,
            "bytes": 0,
            "startTs": 0.0,
            "lastTickTs": 0.0,
            "lastTickBytes": 0,
        }

    def get_install_state(self) -> dict:
        with self._lock:
            return dict(self.install_state)

    def dismiss_install_status(self):
        with self._lock:
            if self.install_state["status"] != "installing":
                self.install_state.update({
                    "status": "idle",
                    "jobId": "",
                    "title": "",
                    "stage": "",
                    "progress": 0.0,
                    "speedMBs": 0.0,
                    "doneBytes": 0,
                    "totalBytes": 0,
                    "error": "",
                    "elapsedSec": 0.0,
                    "fromTelemetry": False,
                })
        self.on_install_change()

    def update_install_status(self, data: dict, client_ip: str = ""):
        now = time.time()
        event = str(data.get("event") or "progress").lower().strip()
        job_id = str(data.get("jobId") or "")
        title = str(data.get("title") or "Switch Title").strip()
        stage = str(data.get("stage") or "").strip()
        err = str(data.get("error") or "").strip()
        try:
            progress = max(0.0, min(100.0, float(data.get("progress", 0.0))))
        except (TypeError, ValueError):
            progress = 0.0
        try:
            speed = max(0.0, float(data.get("speedMBs", 0.0)))
        except (TypeError, ValueError):
            speed = 0.0
        try:
            done_b = max(0, int(data.get("doneBytes", 0)))
        except (TypeError, ValueError):
            done_b = 0
        try:
            total_b = max(0, int(data.get("totalBytes", 0)))
        except (TypeError, ValueError):
            total_b = 0

        log_msg = None
        with self._lock:
            st = self.install_state
            same_job = bool(job_id and job_id == st["jobId"])
            started_at = st["startedAt"] if (same_job and st["startedAt"] > 0) else now
            if event == "start":
                started_at = now

            elapsed = max(0.0, now - started_at)
            st["jobId"] = job_id or st["jobId"]
            st["title"] = title or st["title"]
            st["stage"] = stage
            st["progress"] = 100.0 if event == "done" else progress
            st["speedMBs"] = 0.0 if event in ("done", "failed", "cancelled") else speed
            if done_b > 0 or event == "start":
                st["doneBytes"] = done_b
            if total_b > 0:
                st["totalBytes"] = total_b
            if event == "done" and st["totalBytes"] > 0:
                st["doneBytes"] = st["totalBytes"]
            st["error"] = err
            st["clientIp"] = client_ip or st["clientIp"]
            st["startedAt"] = started_at
            st["updatedAt"] = now
            st["elapsedSec"] = elapsed
            st["fromTelemetry"] = True

            if event == "start":
                st["status"] = "installing"
                sz_txt = f" ({format_bytes(total_b)})" if total_b > 0 else ""
                log_msg = f"[Install] Started: {st['title']}{sz_txt} -> {st['clientIp']}"
            elif event == "progress":
                st["status"] = "installing"
            elif event == "done":
                st["status"] = "done"
                avg = (st["totalBytes"] / (1024 * 1024) / elapsed) if (elapsed > 0.2 and st["totalBytes"] > 0) else 0.0
                bits = []
                if st["totalBytes"] > 0:
                    bits.append(format_bytes(st["totalBytes"]))
                bits.append(f"in {format_duration(elapsed)}")
                if avg > 0.05:
                    bits.append(f"avg {avg:.1f} MB/s")
                log_msg = f"[Install OK] {st['title']} — completed ({', '.join(bits)})"
            elif event == "cancelled":
                st["status"] = "cancelled"
                log_msg = f"[Install] Cancelled: {st['title']}"
            elif event == "failed":
                st["status"] = "failed"
                reason = err or stage or "Unknown error"
                log_msg = f"[Install FAILED] {st['title']} — {reason}"

        if log_msg:
            self.log(log_msg)
        self.on_install_change()

    def note_stream_chunk(self, filename: str, total_bytes: int, chunk_bytes: int, client_ip: str):
        now = time.time()
        notify = False
        with self._lock:
            st = self.install_state
            # Prefer exact Switch telemetry when it's active (updated in the last 10 seconds)
            if st["fromTelemetry"] and st["status"] == "installing" and (now - st["updatedAt"]) < 10.0:
                return

            tr = self._stream_tracker
            if tr["name"] != filename or (now - tr["lastTickTs"]) > 20.0:
                tr["name"] = filename
                tr["total"] = total_bytes
                tr["bytes"] = 0
                tr["startTs"] = now
                tr["lastTickTs"] = now
                tr["lastTickBytes"] = 0

            tr["bytes"] += chunk_bytes
            dt = now - tr["lastTickTs"]
            if dt >= 0.4:
                speed = ((tr["bytes"] - tr["lastTickBytes"]) / (1024.0 * 1024.0)) / dt
                tr["lastTickTs"] = now
                tr["lastTickBytes"] = tr["bytes"]
                pct = min(99.0, (tr["bytes"] / total_bytes) * 100.0) if total_bytes > 0 else 0.0
                st.update({
                    "status": "installing",
                    "title": Path(filename).stem,
                    "stage": f"Streaming file to Switch ({client_ip})",
                    "progress": pct,
                    "speedMBs": speed,
                    "doneBytes": min(tr["bytes"], total_bytes),
                    "totalBytes": total_bytes,
                    "error": "",
                    "clientIp": client_ip,
                    "startedAt": tr["startTs"],
                    "updatedAt": now,
                    "elapsedSec": max(0.0, now - tr["startTs"]),
                    "fromTelemetry": False,
                })
                notify = True
        if notify:
            self.on_install_change()

    def _load_config(self):
        if self.cfg_path.exists():
            try:
                loaded = json.loads(self.cfg_path.read_text(encoding="utf-8"))
                if isinstance(loaded, dict):
                    self.cfg.update(loaded)
            except Exception:
                pass
        else:
            self.save_config()

        try:
            Path(self.cfg["folder"]).mkdir(parents=True, exist_ok=True)
        except OSError:
            pass

    def save_config(self):
        try:
            self.cfg_path.write_text(json.dumps(self.cfg, indent=2) + "\n", encoding="utf-8")
        except OSError as exc:
            self.log(f"[Config] Failed to save config.json: {exc}")

    def log(self, msg: str):
        ts = time.strftime("%H:%M:%S")
        self.on_log(f"[{ts}] {msg}")

    def set_progress(self, text: str, frac: float = -1.0):
        self.on_progress(text, frac)

    def root_folder(self) -> Path:
        return Path(self.cfg["folder"]).resolve()

    def port(self) -> int:
        try:
            p = int(self.cfg.get("port", 8099))
            return p if 1024 <= p <= 65535 else 8099
        except (TypeError, ValueError):
            return 8099

    def switch_url(self) -> str:
        return f"http://{get_lan_ip()}:{self.port()}"

    # ---------------- TitleDB & Artwork ----------------

    @staticmethod
    def _score_entry(rec: dict) -> int:
        if not rec:
            return -1
        return (
            (10 if rec.get("isBase") else 0)
            + (5 if rec.get("description") else 0)
            + (3 if rec.get("bannerUrl") else 0)
            + (2 if rec.get("iconUrl") else 0)
            + (1 if rec.get("genre") else 0)
        )

    def _normalize_titledb_entry(self, raw: dict):
        if not isinstance(raw, dict) or not raw.get("id"):
            return None
        tid = str(raw["id"]).upper().strip()
        if not re.fullmatch(r"[0-9A-F]{16}", tid):
            return None

        cats = raw.get("category")
        genre = " • ".join(str(c) for c in cats[:2] if c) if isinstance(cats, list) else ""
        rel_raw = str(raw.get("releaseDate") or "")
        release_year = rel_raw[:4] if len(rel_raw) >= 4 else ""
        try:
            players = int(raw.get("numberOfPlayers") or 0)
        except (TypeError, ValueError):
            players = 0
        players = players if players > 0 else 0

        desc = clean_description(raw.get("description"), raw.get("intro"))
        intro_raw = raw.get("intro")
        intro = re.sub(r"\s+", " ", intro_raw).strip() if isinstance(intro_raw, str) else ""
        screens = raw.get("screenshots")
        screen_url = ""
        if isinstance(screens, list):
            for u in screens:
                if isinstance(u, str) and u.startswith("http"):
                    screen_url = u
                    break

        banner = raw.get("bannerUrl")
        icon = raw.get("iconUrl")
        name_raw = raw.get("name")
        pub_raw = raw.get("publisher")

        return {
            "id": tid,
            "name": re.sub(r"[™®]", "", name_raw).strip() if isinstance(name_raw, str) else "",
            "publisher": pub_raw.strip() if isinstance(pub_raw, str) else "",
            "description": desc,
            "intro": intro,
            "genre": genre,
            "releaseYear": release_year,
            "players": players,
            "isBase": tid.endswith("000"),
            "bannerUrl": banner if isinstance(banner, str) and banner.startswith("http") else "",
            "iconUrl": icon if isinstance(icon, str) and icon.startswith("http") else "",
            "screenshotUrl": screen_url,
        }

    def _index_record(self, rec: dict):
        ex = self.title_db.get(rec["id"])
        if not ex or self._score_entry(rec) > self._score_entry(ex):
            self.title_db[rec["id"]] = rec
        if rec["isBase"] and rec["name"]:
            k1 = normalize_lookup_name(rec["name"])
            if k1:
                ex1 = self.title_name_map.get(k1)
                if not ex1 or self._score_entry(rec) > self._score_entry(ex1):
                    self.title_name_map[k1] = rec
                k2 = strip_edition_suffix(k1)
                if k2 and len(k2) >= 4 and k2 != k1:
                    ex2 = self.title_name_map.get(k2)
                    if not ex2 or self._score_entry(rec) > self._score_entry(ex2):
                        self.title_name_map[k2] = rec

    def _load_titledb_file(self, fp: Path) -> bool:
        if not fp.exists():
            return False
        try:
            raw = json.loads(fp.read_text(encoding="utf-8"))
            if not isinstance(raw, dict):
                return False
            with self._lock:
                for val in raw.values():
                    rec = self._normalize_titledb_entry(val)
                    if rec:
                        self._index_record(rec)
            return True
        except Exception as exc:
            self.log(f"[TitleDB] Could not parse {fp.name}: {exc}")
            return False

    def load_cached_titledbs(self):
        with self._lock:
            self.title_db.clear()
            self.title_name_map.clear()
        loaded = 0
        for _, fname, _ in TITLEDB_SOURCES:
            if self._load_titledb_file(self.cache_dir / fname):
                loaded += 1
        self.titledb_ready = len(self.title_db) > 0
        if loaded:
            self.log(f"[TitleDB] Loaded {len(self.title_db):,} Switch titles from {loaded} cached region DB(s).")
        self.on_change(False)

    def ensure_titledbs_async(self):
        if self.titledb_loading:
            return
        threading.Thread(target=self._ensure_titledbs_worker, daemon=True).start()

    def _ensure_titledbs_worker(self):
        if self.titledb_loading:
            return
        self.titledb_loading = True
        self.on_change(False)
        try:
            downloaded_any = False
            for idx, (region, fname, url) in enumerate(TITLEDB_SOURCES):
                fp = self.cache_dir / fname
                needs = True
                if fp.exists():
                    st = fp.stat()
                    if st.st_size > 1_000_000 and (time.time() - st.st_mtime < TITLEDB_MAX_AGE_SEC):
                        needs = False
                if not needs:
                    continue
                self.set_progress(f"Downloading {region} TitleDB ({idx + 1}/{len(TITLEDB_SOURCES)})...", (idx + 0.2) / len(TITLEDB_SOURCES))
                self.log(f"[TitleDB] Downloading {region} Switch metadata ({fname})...")
                try:
                    resp = requests.get(url, headers={"User-Agent": f"MonolithNX-Server/{APP_VERSION}"}, timeout=30)
                    resp.raise_for_status()
                    if len(resp.content) > 1_000_000:
                        tmp = fp.with_suffix(".json.tmp")
                        tmp.write_bytes(resp.content)
                        tmp.replace(fp)
                        self._load_titledb_file(fp)
                        downloaded_any = True
                        self.on_change(False)
                except Exception as exc:
                    self.log(f"[TitleDB] {region} download skipped: {exc}")

            self.titledb_ready = len(self.title_db) > 0
            if downloaded_any:
                self.log(f"[TitleDB] Multi-region index ready: {len(self.title_db):,} titles.")
                self.scan_folder()
            self.set_progress("", -1.0)
        finally:
            self.titledb_loading = False
            self.on_change(False)

        # Immediately cache artwork for any games found in the folder
        self.prewarm_catalog_art_async(force_report=False)

    def lookup_title_meta(self, tid_raw: str, fallback_name: str = ""):
        with self._lock:
            if tid_raw:
                tid = str(tid_raw).upper().strip()
                rec = self.title_db.get(tid)
                if not rec and len(tid) == 16:
                    rec = self.title_db.get(tid[:13] + "000")
                if rec and (rec["description"] or rec["bannerUrl"] or rec["iconUrl"]):
                    return rec

            if fallback_name:
                k1 = normalize_lookup_name(fallback_name)
                if k1:
                    if k1 in self.title_name_map:
                        return self.title_name_map[k1]
                    k2 = strip_edition_suffix(k1)
                    if k2 and k2 in self.title_name_map:
                        return self.title_name_map[k2]
                    if k2 and len(k2) >= 6:
                        for key, val in self.title_name_map.items():
                            if len(key) >= 6 and (key.startswith(k2) or k2.startswith(key)):
                                return val
        return None

    @staticmethod
    def to_public_meta(rec: dict, requested_tid: str = ""):
        if not rec:
            return None
        return {
            "id": requested_tid or rec["id"],
            "matchedId": rec["id"],
            "name": rec["name"],
            "publisher": rec["publisher"],
            "description": rec["description"],
            "intro": rec["intro"],
            "genre": rec["genre"],
            "releaseYear": rec["releaseYear"],
            "players": rec["players"],
            "hasBanner": bool(rec["bannerUrl"] or rec["screenshotUrl"]),
            "hasIcon": bool(rec["iconUrl"]),
        }

    def get_cached_art_file(self, tid_raw: str, art_type: str, fallback_name: str = ""):
        tid = str(tid_raw).upper().strip()
        if not re.fullmatch(r"[0-9A-F]{16}", tid):
            return None
        safe_type = art_type if art_type in ("icon", "screen") else "banner"
        cache_path = self.art_cache_dir / f"{tid}_{safe_type}.jpg"
        if cache_path.exists() and cache_path.stat().st_size > 1024:
            return cache_path

        rec = self.lookup_title_meta(tid, fallback_name)
        candidates = []
        if safe_type == "banner":
            if rec and rec["bannerUrl"]:
                candidates.append(rec["bannerUrl"])
            if rec and rec["screenshotUrl"]:
                candidates.append(rec["screenshotUrl"])
            candidates.append(f"https://tinfoil.media/ti/{tid}/1280/720/")
            if rec and rec["id"] != tid:
                candidates.append(f"https://tinfoil.media/ti/{rec['id']}/1280/720/")
        elif safe_type == "screen":
            if rec and rec["screenshotUrl"]:
                candidates.append(rec["screenshotUrl"])
            if rec and rec["bannerUrl"]:
                candidates.append(rec["bannerUrl"])
        else:
            if rec and rec["iconUrl"]:
                candidates.append(rec["iconUrl"])
            candidates.append(f"https://tinfoil.media/ti/{tid}/512/512/")
            if rec and rec["id"] != tid:
                candidates.append(f"https://tinfoil.media/ti/{rec['id']}/512/512/")

        for url in candidates:
            try:
                resp = requests.get(
                    url,
                    headers={"User-Agent": "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36"},
                    timeout=12,
                )
                if resp.status_code != 200 or len(resp.content) < 1024:
                    continue
                # Verify & optimize into a fast, Switch-friendly JPEG (saves ~10x Wi-Fi transfer & SD space!)
                im = Image.open(BytesIO(resp.content)).convert("RGB")
                if safe_type == "banner":
                    if im.width > 960 or im.height > 540:
                        im.thumbnail((960, 540), Image.LANCZOS)
                else:
                    if im.width > 512 or im.height > 512:
                        im.thumbnail((512, 512), Image.LANCZOS)
                tmp = cache_path.with_suffix(".jpg.tmp")
                im.save(tmp, format="JPEG", quality=88, optimize=True)
                tmp.replace(cache_path)
                return cache_path
            except Exception:
                continue
        return None

    def prewarm_catalog_art_async(self, force_report: bool = True):
        if self.art_prewarming:
            self.set_progress("Artwork sync already in progress...", 0.5)
            return
        threading.Thread(target=self._prewarm_art_worker, args=(force_report,), daemon=True).start()

    def _prewarm_art_worker(self, force_report: bool):
        if self.art_prewarming:
            return
        self.art_prewarming = True
        try:
            # Wait briefly if TitleDB is still finishing its initial download
            while self.titledb_loading:
                time.sleep(0.25)

            with self._lock:
                snapshot = list(self.catalog)
            if not snapshot:
                if force_report:
                    self.set_progress("No games found in folder to cache artwork for.", -1.0)
                return

            jobs = []
            for g in snapshot:
                tid = g.get("artId") or g.get("baseId") or ""
                if not re.fullmatch(r"[0-9A-F]{16}", tid):
                    continue
                for art_type in ("banner", "icon"):
                    fp = self.art_cache_dir / f"{tid}_{art_type}.jpg"
                    if not fp.exists() or fp.stat().st_size <= 1024:
                        jobs.append((tid, art_type, g.get("title", "")))

            if not jobs:
                if force_report:
                    self.set_progress(f"All artwork already cached ({self.cached_art_count()} files ready).", -1.0)
                    self.log(f"[Artwork] All {len(snapshot)} games already have cached banners & box art.")
                return

            total = len(jobs)
            completed = 0
            succeeded = 0
            self.log(f"[Artwork] Downloading & optimizing {total} artwork image(s)...")
            self.set_progress(f"Caching artwork 0 / {total}...", 0.02)

            with ThreadPoolExecutor(max_workers=4) as pool:
                futs = [pool.submit(self.get_cached_art_file, j[0], j[1], j[2]) for j in jobs]
                for fut in as_completed(futs):
                    completed += 1
                    try:
                        if fut.result() is not None:
                            succeeded += 1
                    except Exception:
                        pass
                    self.set_progress(f"Caching artwork {completed} / {total}...", completed / total)
                    # Refresh KPI & thumbnails live every 4 images so user sees instant feedback
                    if completed % 4 == 0 or completed == total:
                        self.on_change(True)

            self.log(f"[Artwork] Finished: cached {succeeded}/{total} image(s) in {self.art_cache_dir}")
            self.set_progress(f"Cached {succeeded} artwork image(s) — ready for Switch!", -1.0)
            self.on_change(True)
        finally:
            self.art_prewarming = False

    def cached_art_count(self) -> int:
        try:
            return sum(1 for p in self.art_cache_dir.glob("*.jpg") if p.stat().st_size > 1024)
        except OSError:
            return 0

    # ---------------- Folder Scanning ----------------

    def scan_folder(self):
        root = self.root_folder()
        raw_files = []
        if root.exists():
            for dirpath, _, filenames in os.walk(root):
                for fname in filenames:
                    ext = Path(fname).suffix.lower()
                    if ext not in SUPPORTED_EXTS:
                        continue
                    full = Path(dirpath) / fname
                    try:
                        size = full.stat().st_size
                    except OSError:
                        continue
                    rel = full.relative_to(root).as_posix()
                    m_tid = TID_REGEX.search(fname)
                    tid = m_tid.group(1).upper() if m_tid else ""
                    if not tid and ext == ".nsp":
                        tid = sniff_title_id_from_nsp(full)
                    kind, base_id = classify_file(tid, fname)
                    m_ver = VER_REGEX.search(fname)
                    version = int(m_ver.group(1)) if m_ver else 0
                    url = "/download/" + "/".join(quote(part, safe="") for part in rel.split("/"))
                    raw_files.append({
                        "id": tid,
                        "baseId": base_id,
                        "title": clean_title(fname),
                        "filename": fname,
                        "ext": ext[1:],
                        "kind": kind,
                        "version": version,
                        "size": size,
                        "url": url,
                    })

        groups = {}
        for f in raw_files:
            key = f["baseId"] or ("NAME:" + f["title"].lower())
            if key not in groups:
                groups[key] = {
                    "baseId": f["baseId"],
                    "title": f["title"],
                    "baseFile": None,
                    "updateFile": None,
                    "dlcFiles": [],
                }
            g = groups[key]
            if f["kind"] == "base":
                g["title"] = f["title"]
                if not g["baseId"] and f["baseId"]:
                    g["baseId"] = f["baseId"]
                if not g["baseFile"] or f["size"] > g["baseFile"]["size"]:
                    g["baseFile"] = f
            elif f["kind"] == "update":
                if not g["updateFile"] or f["version"] > g["updateFile"]["version"]:
                    g["updateFile"] = f
            else:
                g["dlcFiles"].append(f)

        catalog = []
        for g in groups.values():
            files = []
            if g["baseFile"]:
                files.append(g["baseFile"])
            if g["updateFile"]:
                files.append(g["updateFile"])
            files.extend(g["dlcFiles"])

            total_size = sum(x["size"] for x in files)
            meta = self.lookup_title_meta(g["baseId"], g["title"])
            art_id = g["baseId"] or (meta["id"] if meta else "")
            catalog.append({
                "baseId": g["baseId"] or "",
                "artId": art_id,
                "title": (meta["name"] if meta and meta["name"] else g["title"]),
                "publisher": meta["publisher"] if meta else "",
                "genre": meta["genre"] if meta else "",
                "releaseYear": meta["releaseYear"] if meta else "",
                "players": meta["players"] if meta else 0,
                "description": meta["description"] if meta else "",
                "hasBase": bool(g["baseFile"]),
                "hasUpdate": bool(g["updateFile"]),
                "updateVersion": g["updateFile"]["version"] if g["updateFile"] else 0,
                "dlcCount": len(g["dlcFiles"]),
                "totalSize": total_size,
                "sizeGB": round(total_size / (1024 ** 3), 2),
                "files": [
                    {
                        "id": x["id"],
                        "kind": x["kind"],
                        "version": x["version"],
                        "size": x["size"],
                        "ext": x["ext"],
                        "url": x["url"],
                    }
                    for x in files
                ],
            })

        catalog.sort(key=lambda x: x["title"].lower())
        with self._lock:
            self.catalog = catalog
        self.log(f"[Scanner] Found {len(catalog)} grouped game(s) ({len(raw_files)} file(s)) in {root}")
        self.on_change(True)
        return catalog

    # ---------------- HTTP Server Lifecycle ----------------

    def start_server(self) -> tuple[bool, str]:
        if self.running:
            return True, "Already running"
        backend = self
        self.last_error = ""

        class MonolithRequestHandler(BaseHTTPRequestHandler):
            protocol_version = "HTTP/1.1"

            def log_message(self, fmt, *args):
                pass

            def _send_cors(self):
                self.send_header("Access-Control-Allow-Origin", "*")

            def _send_bytes(self, code: int, content_type: str, body: bytes, cache_ctrl: str = "no-cache"):
                self.send_response(code)
                self._send_cors()
                self.send_header("Content-Type", content_type)
                self.send_header("Content-Length", str(len(body)))
                self.send_header("Cache-Control", cache_ctrl)
                self.end_headers()
                if self.command != "HEAD":
                    self.wfile.write(body)

            def do_OPTIONS(self):
                self.send_response(204)
                self._send_cors()
                self.send_header("Access-Control-Allow-Methods", "GET, HEAD, POST, OPTIONS")
                self.send_header("Access-Control-Allow-Headers", "Content-Type")
                self.send_header("Content-Length", "0")
                self.end_headers()

            def do_POST(self):
                parsed = urlparse(self.path)
                if parsed.path == "/api/install-status":
                    try:
                        clen = int(self.headers.get("Content-Length") or "0")
                        clen = max(0, min(clen, 32768))
                        raw = self.rfile.read(clen) if clen > 0 else b"{}"
                        data = json.loads(raw.decode("utf-8", errors="replace"))
                        if isinstance(data, dict):
                            backend.update_install_status(data, self.client_address[0])
                        self._send_bytes(200, "application/json; charset=utf-8", b'{"ok":true}')
                    except Exception as exc:
                        self._send_bytes(400, "application/json; charset=utf-8", json.dumps({"ok": False, "error": str(exc)}).encode("utf-8"))
                    return
                self._send_bytes(404, "text/plain", b"Not found")

            def do_HEAD(self):
                self._handle_request(head_only=True)

            def do_GET(self):
                self._handle_request(head_only=False)

            def _handle_request(self, head_only: bool):
                parsed = urlparse(self.path)
                pathname = parsed.path
                qs = parse_qs(parsed.query)

                try:
                    if pathname in ("/", "/health"):
                        with backend._lock:
                            cnt = len(backend.catalog)
                            tdb = len(backend.title_db)
                        payload = json.dumps({
                            "app": APP_NAME,
                            "version": APP_VERSION,
                            "status": "online",
                            "games": cnt,
                            "titleDb": tdb,
                        }).encode("utf-8")
                        self._send_bytes(200, "application/json; charset=utf-8", payload)
                        return

                    if pathname == "/api/catalog.json":
                        with backend._lock:
                            games_copy = list(backend.catalog)
                            tdb_cnt = len(backend.title_db)
                        payload = json.dumps({
                            "serverName": socket.gethostname(),
                            "ip": get_lan_ip(),
                            "port": backend.port(),
                            "folder": str(backend.root_folder()),
                            "titleDbCount": tdb_cnt,
                            "count": len(games_copy),
                            "games": games_copy,
                        }, indent=2, ensure_ascii=False).encode("utf-8")
                        backend.log(f"[Switch] Catalog synced ({len(games_copy)} games) -> {self.client_address[0]}")
                        self._send_bytes(200, "application/json; charset=utf-8", payload)
                        return

                    if pathname.startswith("/api/meta/"):
                        tid = re.sub(r"[^0-9A-Fa-f]", "", unquote(pathname[len("/api/meta/"):])).upper()
                        name = (qs.get("name") or [""])[0]
                        rec = backend.lookup_title_meta(tid, name)
                        if not rec:
                            self._send_bytes(404, "application/json; charset=utf-8", json.dumps({"found": False, "id": tid}).encode("utf-8"))
                            return
                        out = {"found": True}
                        out.update(backend.to_public_meta(rec, tid))
                        self._send_bytes(200, "application/json; charset=utf-8", json.dumps(out).encode("utf-8"), "public, max-age=86400")
                        return

                    if pathname == "/api/meta":
                        ids_raw = (qs.get("ids") or [""])[0]
                        ids = [x.strip().upper() for x in ids_raw.split(",") if re.fullmatch(r"[0-9A-Fa-f]{16}", x.strip())]
                        titles = {}
                        for tid in ids:
                            rec = backend.lookup_title_meta(tid, "")
                            if rec:
                                titles[tid] = backend.to_public_meta(rec, tid)
                        payload = json.dumps({
                            "ready": backend.titledb_ready,
                            "count": len(titles),
                            "titles": titles,
                        }).encode("utf-8")
                        self._send_bytes(200, "application/json; charset=utf-8", payload)
                        return

                    if pathname.startswith("/api/art/"):
                        tid = re.sub(r"[^0-9A-Fa-f]", "", unquote(pathname[len("/api/art/"):])).upper()
                        art_type = ((qs.get("type") or ["banner"])[0]).lower()
                        name = (qs.get("name") or [""])[0]
                        art_file = backend.get_cached_art_file(tid, art_type, name)
                        if not art_file:
                            self._send_bytes(404, "text/plain", b"Artwork not found")
                            return
                        data = art_file.read_bytes()
                        self._send_bytes(200, "image/jpeg", data, "public, max-age=604800")
                        return

                    if pathname == "/api/rescan":
                        lst = backend.scan_folder()
                        backend.prewarm_catalog_art_async(force_report=False)
                        payload = json.dumps({
                            "ok": True,
                            "count": len(lst),
                            "titleDbCount": len(backend.title_db),
                        }).encode("utf-8")
                        self._send_bytes(200, "application/json; charset=utf-8", payload)
                        return

                    if pathname.startswith("/download/"):
                        rel = unquote(pathname[len("/download/"):]).lstrip("/\\")
                        root = backend.root_folder()
                        target = (root / rel).resolve()
                        if not str(target).startswith(str(root)) or not target.is_file():
                            self._send_bytes(404, "text/plain", b"File not found")
                            return

                        total = target.stat().st_size
                        start, end = 0, total - 1
                        status = 200
                        range_hdr = self.headers.get("Range")
                        if range_hdr and range_hdr.startswith("bytes="):
                            part = range_hdr[6:].split(",")[0]
                            s_str, _, e_str = part.partition("-")
                            try:
                                if s_str:
                                    start = int(s_str)
                                if e_str:
                                    end = min(int(e_str), total - 1)
                            except ValueError:
                                self._send_bytes(416, "text/plain", b"Invalid range")
                                return
                            if start < 0 or start > end or start >= total:
                                self._send_bytes(416, "text/plain", b"Range not satisfiable")
                                return
                            status = 206

                        length = (end - start) + 1
                        self.send_response(status)
                        self._send_cors()
                        self.send_header("Content-Type", "application/octet-stream")
                        self.send_header("Accept-Ranges", "bytes")
                        self.send_header("Content-Length", str(length))
                        if status == 206:
                            self.send_header("Content-Range", f"bytes {start}-{end}/{total}")
                        self.end_headers()
                        if head_only:
                            return

                        # Avoid noisy 64 KB header-probe log lines; only log big streams when Switch telemetry isn't active
                        st_snap = backend.get_install_state()
                        telemetry_active = (
                            st_snap["fromTelemetry"]
                            and st_snap["status"] == "installing"
                            and (time.time() - st_snap["updatedAt"]) < 10.0
                        )
                        if start == 0 and length > 131072 and not telemetry_active:
                            backend.log(f"[Stream] Sending {target.name} ({format_bytes(total)}) -> {self.client_address[0]}")
                        backend.active_transfers += 1
                        try:
                            with target.open("rb") as f:
                                f.seek(start)
                                remaining = length
                                while remaining > 0:
                                    chunk = f.read(min(512 * 1024, remaining))
                                    if not chunk:
                                        break
                                    self.wfile.write(chunk)
                                    n_sent = len(chunk)
                                    remaining -= n_sent
                                    if length > 131072:
                                        backend.note_stream_chunk(target.name, total, n_sent, self.client_address[0])
                        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
                            pass
                        finally:
                            backend.active_transfers = max(0, backend.active_transfers - 1)
                        return

                    self._send_bytes(404, "text/plain", b"Not found")
                except Exception as exc:
                    backend.log(f"[HTTP] Error on {pathname}: {exc}")

        class ReusableThreadingHTTPServer(ThreadingHTTPServer):
            allow_reuse_address = True
            daemon_threads = True

        try:
            self._httpd = ReusableThreadingHTTPServer(("0.0.0.0", self.port()), MonolithRequestHandler)
        except OSError as exc:
            self.last_error = f"Port {self.port()} is already in use — stop any older server or change port."
            self.log(f"[Server] Could not bind port {self.port()}: {exc}")
            self.set_progress(self.last_error, -1.0)
            self.on_change(False)
            return False, str(exc)

        self.running = True
        self._server_thread = threading.Thread(target=self._httpd.serve_forever, daemon=True)
        self._server_thread.start()
        self.log(f"[Server] Online at {self.switch_url()}  (Folder: {self.root_folder()})")
        self.on_change(False)
        return True, "Started"

    def stop_server(self):
        if not self.running:
            return
        self.running = False
        httpd = self._httpd
        self._httpd = None
        if httpd:
            try:
                httpd.shutdown()
                httpd.server_close()
            except Exception:
                pass
        self.log("[Server] Stopped.")
        self.on_change(False)


# ---------------- Windows Startup Registry Helper ----------------

RUN_REG_PATH = r"Software\Microsoft\Windows\CurrentVersion\Run"
RUN_REG_NAME = "MonolithNXServer"


def is_startup_enabled() -> bool:
    if not winreg:
        return False
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_REG_PATH, 0, winreg.KEY_READ) as key:
            val, _ = winreg.QueryValueEx(key, RUN_REG_NAME)
            return bool(val)
    except OSError:
        return False


def set_startup_enabled(enable: bool) -> bool:
    if not winreg:
        return False
    try:
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, RUN_REG_PATH, 0, winreg.KEY_SET_VALUE) as key:
            if enable:
                if getattr(sys, "frozen", False):
                    cmd = f'"{sys.executable}" --minimized'
                else:
                    cmd = f'"{sys.executable}" "{Path(__file__).resolve()}" --minimized'
                winreg.SetValueEx(key, RUN_REG_NAME, 0, winreg.REG_SZ, cmd)
            else:
                try:
                    winreg.DeleteValue(key, RUN_REG_NAME)
                except FileNotFoundError:
                    pass
        return True
    except OSError:
        return False


# ---------------- Monolith Cinema Desktop GUI ----------------

COL_BG = "#060911"
COL_CARD = "#0e1422"
COL_ROW = "#131b2e"
COL_BORDER = "#1f2a44"
COL_GOLD = "#f59e0b"
COL_CYAN = "#38bdf8"
COL_EMERALD = "#10b981"
COL_CRIMSON = "#ef4444"
COL_TEXT = "#f8fafc"
COL_MUTED = "#94a3b8"


class MonolithServerApp(ctk.CTk):
    def __init__(self, start_minimized: bool = False):
        super().__init__()
        ctk.set_appearance_mode("dark")
        ctk.set_default_color_theme("blue")

        self.title(f"{APP_NAME}  v{APP_VERSION}")
        self.geometry("1020x770")
        self.minsize(900, 670)
        self.configure(fg_color=COL_BG)

        self.bundle_dir = get_bundle_dir()
        self.ico_path = self.bundle_dir / "assets" / "monolith.ico"
        self.logo_path = self.bundle_dir / "assets" / "logo.png"
        if self.ico_path.exists():
            try:
                self.iconbitmap(str(self.ico_path))
            except Exception:
                pass

        self._log_queue = queue.Queue()
        self._progress_state = ("", -1.0)
        self._progress_dirty = False
        self._install_dirty = True
        self._kpi_dirty = False
        self._list_dirty = False
        self._thumb_cache = {}
        self._tray_icon = None
        self._quitting = False

        self.backend = MonolithBackend(
            on_log=self._enqueue_log,
            on_change=self._mark_dirty,
            on_progress=self._update_progress,
            on_install_change=self._mark_install_dirty,
        )

        self._build_ui()
        self._start_tray()
        self.protocol("WM_DELETE_WINDOW", self._on_close_request)

        threading.Thread(target=self._initial_boot, daemon=True).start()
        self.after(120, self._poll_ui)

        if start_minimized:
            self.after(200, self.withdraw)

    def _enqueue_log(self, msg: str):
        self._log_queue.put(msg)

    def _mark_dirty(self, list_dirty: bool = False):
        self._kpi_dirty = True
        if list_dirty:
            self._list_dirty = True

    def _update_progress(self, text: str, frac: float = -1.0):
        self._progress_state = (text, frac)
        self._progress_dirty = True

    def _mark_install_dirty(self):
        self._install_dirty = True

    def _initial_boot(self):
        self.backend.load_cached_titledbs()
        self.backend.scan_folder()
        self.backend.start_server()
        self.backend.ensure_titledbs_async()

    def _build_ui(self):
        self.grid_columnconfigure(0, weight=1)
        self.grid_rowconfigure(4, weight=1)

        # 1. Header Bar
        hdr = ctk.CTkFrame(self, fg_color=COL_CARD, corner_radius=16, border_width=1, border_color=COL_BORDER)
        hdr.grid(row=0, column=0, sticky="ew", padx=18, pady=(16, 10))
        hdr.grid_columnconfigure(1, weight=1)

        if self.logo_path.exists():
            logo_im = Image.open(self.logo_path).convert("RGBA")
            self._logo_ctk = ctk.CTkImage(light_image=logo_im, dark_image=logo_im, size=(44, 44))
            ctk.CTkLabel(hdr, image=self._logo_ctk, text="").grid(row=0, column=0, rowspan=2, padx=(16, 12), pady=12)

        ctk.CTkLabel(hdr, text=APP_NAME, font=ctk.CTkFont(size=20, weight="bold"), text_color=COL_TEXT).grid(
            row=0, column=1, sticky="sw", pady=(12, 0)
        )
        ctk.CTkLabel(
            hdr,
            text=f"v{APP_VERSION}  •  Wi-Fi Game Streamer, Multi-Region TitleDB & HD Artwork Proxy",
            font=ctk.CTkFont(size=12),
            text_color=COL_MUTED,
        ).grid(row=1, column=1, sticky="nw", pady=(0, 12))

        btn_box = ctk.CTkFrame(hdr, fg_color="transparent")
        btn_box.grid(row=0, column=2, rowspan=2, padx=16, pady=12)

        self.status_badge = ctk.CTkLabel(
            btn_box,
            text="● STARTING",
            font=ctk.CTkFont(size=12, weight="bold"),
            text_color=COL_GOLD,
            fg_color="#1d2436",
            corner_radius=14,
            padx=12,
            pady=6,
        )
        self.status_badge.pack(side="left", padx=(0, 10))

        self.rescan_btn = ctk.CTkButton(
            btn_box,
            text="↻ Rescan",
            width=96,
            height=34,
            corner_radius=17,
            fg_color="#182238",
            hover_color="#233152",
            border_width=1,
            border_color=COL_CYAN,
            text_color=COL_CYAN,
            font=ctk.CTkFont(size=13, weight="bold"),
            command=self._rescan_clicked,
        )
        self.rescan_btn.pack(side="left", padx=(0, 8))

        self.toggle_btn = ctk.CTkButton(
            btn_box,
            text="Stop Server",
            width=116,
            height=34,
            corner_radius=17,
            fg_color=COL_CRIMSON,
            hover_color="#dc2626",
            text_color=COL_TEXT,
            font=ctk.CTkFont(size=13, weight="bold"),
            command=self._toggle_server,
        )
        self.toggle_btn.pack(side="left")

        # 2. Connection & Folder Settings Card
        ctrl = ctk.CTkFrame(self, fg_color=COL_CARD, corner_radius=16, border_width=1, border_color=COL_BORDER)
        ctrl.grid(row=1, column=0, sticky="ew", padx=18, pady=(0, 10))
        ctrl.grid_columnconfigure(1, weight=1)

        # Row 0: Switch URL + Copy + Allow Firewall
        ctk.CTkLabel(ctrl, text="Switch URL", font=ctk.CTkFont(size=13, weight="bold"), text_color=COL_MUTED).grid(
            row=0, column=0, sticky="w", padx=(16, 10), pady=(14, 6)
        )
        url_row = ctk.CTkFrame(ctrl, fg_color="transparent")
        url_row.grid(row=0, column=1, sticky="ew", padx=(0, 16), pady=(14, 6))
        url_row.grid_columnconfigure(0, weight=1)

        self.url_entry = ctk.CTkEntry(
            url_row,
            height=34,
            corner_radius=10,
            fg_color="#0a1628",
            border_color=COL_CYAN,
            text_color=COL_CYAN,
            font=ctk.CTkFont(size=14, weight="bold"),
        )
        self.url_entry.grid(row=0, column=0, sticky="ew", padx=(0, 8))
        self.url_entry.insert(0, self.backend.switch_url())
        self.url_entry.configure(state="readonly")

        self.copy_btn = ctk.CTkButton(
            url_row, text="Copy URL", width=104, height=34, corner_radius=10,
            fg_color=COL_GOLD, hover_color="#d97706", text_color="#05070c",
            font=ctk.CTkFont(size=12, weight="bold"), command=self._copy_url
        )
        self.copy_btn.grid(row=0, column=1, padx=(0, 8))

        ctk.CTkButton(
            url_row, text="Allow Firewall", width=116, height=34, corner_radius=10,
            fg_color="#182238", hover_color="#233152", text_color=COL_EMERALD,
            border_width=1, border_color=COL_EMERALD,
            font=ctk.CTkFont(size=12, weight="bold"), command=self._allow_firewall
        ).grid(row=0, column=2)

        # Row 1: Games Folder + Browse + Port + Options
        ctk.CTkLabel(ctrl, text="Games Folder", font=ctk.CTkFont(size=13, weight="bold"), text_color=COL_MUTED).grid(
            row=1, column=0, sticky="w", padx=(16, 10), pady=(4, 14)
        )
        fld_row = ctk.CTkFrame(ctrl, fg_color="transparent")
        fld_row.grid(row=1, column=1, sticky="ew", padx=(0, 16), pady=(4, 14))
        fld_row.grid_columnconfigure(0, weight=1)

        self.folder_entry = ctk.CTkEntry(
            fld_row,
            height=34,
            corner_radius=10,
            fg_color="#090e1a",
            border_color=COL_BORDER,
            text_color=COL_TEXT,
            font=ctk.CTkFont(size=13),
        )
        self.folder_entry.grid(row=0, column=0, sticky="ew", padx=(0, 8))
        self.folder_entry.insert(0, str(self.backend.root_folder()))
        self.folder_entry.bind("<Return>", lambda _e: self._apply_folder_entry())

        ctk.CTkButton(
            fld_row, text="Browse...", width=92, height=34, corner_radius=10,
            fg_color="#1f2a44", hover_color="#2b3a5e", text_color=COL_TEXT,
            font=ctk.CTkFont(size=12, weight="bold"), command=self._browse_folder
        ).grid(row=0, column=1, padx=(0, 12))

        ctk.CTkLabel(fld_row, text="Port:", font=ctk.CTkFont(size=12, weight="bold"), text_color=COL_MUTED).grid(
            row=0, column=2, padx=(0, 4)
        )
        self.port_entry = ctk.CTkEntry(
            fld_row, width=70, height=34, corner_radius=10,
            fg_color="#090e1a", border_color=COL_BORDER, text_color=COL_TEXT,
            font=ctk.CTkFont(size=13),
        )
        self.port_entry.grid(row=0, column=3, padx=(0, 6))
        self.port_entry.insert(0, str(self.backend.port()))

        ctk.CTkButton(
            fld_row, text="Apply", width=64, height=34, corner_radius=10,
            fg_color="#1f2a44", hover_color="#2b3a5e", text_color=COL_GOLD,
            font=ctk.CTkFont(size=12, weight="bold"), command=self._apply_port
        ).grid(row=0, column=4, padx=(0, 14))

        self.startup_var = ctk.BooleanVar(value=is_startup_enabled())
        ctk.CTkCheckBox(
            fld_row, text="Start with Windows", variable=self.startup_var,
            font=ctk.CTkFont(size=12), text_color=COL_MUTED,
            fg_color=COL_GOLD, hover_color="#d97706", border_color=COL_BORDER,
            command=self._toggle_startup
        ).grid(row=0, column=5, padx=(0, 10))

        self.tray_var = ctk.BooleanVar(value=bool(self.backend.cfg.get("closeToTray", True)))
        ctk.CTkCheckBox(
            fld_row, text="Close to Tray", variable=self.tray_var,
            font=ctk.CTkFont(size=12), text_color=COL_MUTED,
            fg_color=COL_CYAN, hover_color="#0ea5e9", border_color=COL_BORDER,
            command=self._toggle_tray_pref
        ).grid(row=0, column=6)

        # 3. KPI Metrics Row
        stats = ctk.CTkFrame(self, fg_color="transparent")
        stats.grid(row=2, column=0, sticky="ew", padx=18, pady=(0, 10))
        for i in range(4):
            stats.grid_columnconfigure(i, weight=1)

        self.kpi_games = self._make_kpi(stats, 0, "GROUPED GAMES", "0", COL_TEXT)
        self.kpi_size = self._make_kpi(stats, 1, "TOTAL LIBRARY SIZE", "0.00 GB", COL_GOLD)
        self.kpi_tdb = self._make_kpi(stats, 2, "TITLEDB INDEX (US/GB/AU)", "Loading...", COL_CYAN)
        self.kpi_art = self._make_kpi(stats, 3, "CACHED ARTWORK", "0 files", COL_EMERALD)

        # 3.5 Live Switch Install Status Panel (always visible across both tabs)
        self.install_card = ctk.CTkFrame(
            self, fg_color=COL_CARD, corner_radius=14, border_width=1, border_color=COL_BORDER
        )
        self.install_card.grid(row=3, column=0, sticky="ew", padx=18, pady=(0, 10))
        self.install_card.grid_columnconfigure(1, weight=1)

        self.install_badge = ctk.CTkLabel(
            self.install_card,
            text="○ IDLE",
            font=ctk.CTkFont(size=11, weight="bold"),
            text_color=COL_MUTED,
            fg_color="#151d30",
            corner_radius=10,
            padx=10,
            pady=4,
        )
        self.install_badge.grid(row=0, column=0, padx=(14, 10), pady=(10, 4), sticky="w")

        self.install_title_lbl = ctk.CTkLabel(
            self.install_card,
            text="Switch Install Status — Ready for incoming installs",
            font=ctk.CTkFont(size=13, weight="bold"),
            text_color=COL_TEXT,
            anchor="w",
        )
        self.install_title_lbl.grid(row=0, column=1, sticky="ew", pady=(10, 4))

        self.install_meta_lbl = ctk.CTkLabel(
            self.install_card,
            text="",
            font=ctk.CTkFont(size=12, weight="bold"),
            text_color=COL_CYAN,
            anchor="e",
        )
        self.install_meta_lbl.grid(row=0, column=2, padx=(10, 10), pady=(10, 4), sticky="e")

        self.install_dismiss_btn = ctk.CTkButton(
            self.install_card,
            text="Clear",
            width=62,
            height=24,
            corner_radius=12,
            fg_color="#182238",
            hover_color="#233152",
            text_color=COL_MUTED,
            font=ctk.CTkFont(size=11, weight="bold"),
            command=self.backend.dismiss_install_status,
        )

        self.install_detail_lbl = ctk.CTkLabel(
            self.install_card,
            text="Start an install on your Switch to see live progress, transfer speed, and completion status here.",
            font=ctk.CTkFont(size=11),
            text_color=COL_MUTED,
            anchor="w",
        )
        self.install_detail_lbl.grid(row=1, column=0, columnspan=4, sticky="ew", padx=14, pady=(0, 6))

        self.install_bar = ctk.CTkProgressBar(
            self.install_card, height=8, corner_radius=4, progress_color=COL_CYAN, fg_color="#182238"
        )
        self.install_bar.set(0)
        self.install_bar.grid(row=2, column=0, columnspan=4, sticky="ew", padx=14, pady=(0, 11))

        # 4. Tabbed Main View (Games Library + Activity Log)
        self.tabs = ctk.CTkTabview(
            self,
            fg_color=COL_CARD,
            corner_radius=16,
            border_width=1,
            border_color=COL_BORDER,
            segmented_button_fg_color="#090e1a",
            segmented_button_selected_color=COL_GOLD,
            segmented_button_selected_hover_color="#d97706",
            segmented_button_unselected_color="#111827",
            segmented_button_unselected_hover_color="#1e293b",
            text_color=COL_TEXT,
        )
        self.tabs.grid(row=4, column=0, sticky="nsew", padx=18, pady=(0, 16))
        tab_games = self.tabs.add("Games Library")
        tab_log = self.tabs.add("Activity Log")

        # Games Library Tab
        tab_games.grid_columnconfigure(0, weight=1)
        tab_games.grid_rowconfigure(2, weight=1)

        search_bar = ctk.CTkFrame(tab_games, fg_color="transparent")
        search_bar.grid(row=0, column=0, sticky="ew", padx=10, pady=(6, 6))
        search_bar.grid_columnconfigure(0, weight=1)

        self.search_var = ctk.StringVar()
        self.search_var.trace_add("write", lambda *_: self._refresh_games_list())
        ctk.CTkEntry(
            search_bar,
            textvariable=self.search_var,
            placeholder_text="Filter games by title, genre, or Title ID...",
            height=34,
            corner_radius=10,
            fg_color="#090e1a",
            border_color=COL_BORDER,
            text_color=COL_TEXT,
        ).grid(row=0, column=0, sticky="ew", padx=(0, 10))

        self.art_btn = ctk.CTkButton(
            search_bar,
            text="Sync Missing Artwork",
            width=164,
            height=34,
            corner_radius=10,
            fg_color="#182238",
            hover_color="#233152",
            text_color=COL_EMERALD,
            border_width=1,
            border_color=COL_EMERALD,
            font=ctk.CTkFont(size=12, weight="bold"),
            command=self._precache_art_clicked,
        )
        self.art_btn.grid(row=0, column=1)

        # Live Status / Progress Strip (visible whenever TitleDB or Artwork sync or error happens)
        self.progress_frame = ctk.CTkFrame(tab_games, fg_color="#0a1628", corner_radius=10, border_width=1, border_color=COL_BORDER)
        self.progress_frame.grid(row=1, column=0, sticky="ew", padx=10, pady=(0, 8))
        self.progress_frame.grid_columnconfigure(0, weight=1)

        self.progress_label = ctk.CTkLabel(
            self.progress_frame, text="Ready — point your Switch to the URL above.",
            font=ctk.CTkFont(size=12), text_color=COL_CYAN, anchor="w"
        )
        self.progress_label.grid(row=0, column=0, sticky="ew", padx=12, pady=(6, 4))

        self.progress_bar = ctk.CTkProgressBar(
            self.progress_frame, height=6, corner_radius=3, progress_color=COL_EMERALD, fg_color="#1e293b"
        )
        self.progress_bar.set(0)

        self.games_scroll = ctk.CTkScrollableFrame(tab_games, fg_color="#090d18", corner_radius=12)
        self.games_scroll.grid(row=2, column=0, sticky="nsew", padx=10, pady=(0, 10))
        self.games_scroll.grid_columnconfigure(0, weight=1)

        # Activity Log Tab
        tab_log.grid_columnconfigure(0, weight=1)
        tab_log.grid_rowconfigure(0, weight=1)

        self.log_box = ctk.CTkTextbox(
            tab_log,
            fg_color="#080c16",
            text_color="#cbd5e1",
            font=ctk.CTkFont(family="Consolas", size=12),
            corner_radius=12,
            border_width=1,
            border_color=COL_BORDER,
        )
        self.log_box.grid(row=0, column=0, sticky="nsew", padx=10, pady=(8, 8))
        self.log_box.configure(state="disabled")

        ctk.CTkButton(
            tab_log,
            text="Clear Log",
            width=100,
            height=30,
            corner_radius=10,
            fg_color="#182238",
            hover_color="#233152",
            text_color=COL_MUTED,
            command=self._clear_log,
        ).grid(row=1, column=0, sticky="e", padx=10, pady=(0, 8))

    def _make_kpi(self, parent, col: int, label: str, initial: str, accent: str):
        card = ctk.CTkFrame(parent, fg_color=COL_CARD, corner_radius=14, border_width=1, border_color=COL_BORDER)
        pad = (0, 8) if col < 3 else (0, 0)
        card.grid(row=0, column=col, sticky="ew", padx=pad)
        ctk.CTkLabel(card, text=label, font=ctk.CTkFont(size=10, weight="bold"), text_color=COL_MUTED).pack(
            anchor="w", padx=14, pady=(10, 2)
        )
        val = ctk.CTkLabel(card, text=initial, font=ctk.CTkFont(size=18, weight="bold"), text_color=accent)
        val.pack(anchor="w", padx=14, pady=(0, 10))
        return val

    # ---------------- UI Actions ----------------

    def _toggle_server(self):
        if self.backend.running:
            self.backend.stop_server()
            self._update_progress("Server stopped.", -1.0)
        else:
            ok, err = self.backend.start_server()
            if ok:
                self._update_progress(f"Server online at {self.backend.switch_url()}", -1.0)
            else:
                self._enqueue_log(f"[Error] Failed to start server: {err}")

    def _rescan_clicked(self):
        self._update_progress("Rescanning games folder...", 0.15)
        def worker():
            self.backend.scan_folder()
            self.backend.prewarm_catalog_art_async(force_report=True)
        threading.Thread(target=worker, daemon=True).start()

    def _precache_art_clicked(self):
        self._update_progress("Checking artwork cache...", 0.05)
        self.backend.prewarm_catalog_art_async(force_report=True)

    def _copy_url(self):
        url = self.backend.switch_url()
        self.clipboard_clear()
        self.clipboard_append(url)
        self.copy_btn.configure(text="Copied!")
        self.after(1500, lambda: self.copy_btn.configure(text="Copy URL"))
        self._update_progress(f"Copied {url} to clipboard.", -1.0)

    def _browse_folder(self):
        chosen = filedialog.askdirectory(initialdir=str(self.backend.root_folder()), title="Select Switch Games Folder")
        if not chosen:
            return
        self.folder_entry.delete(0, "end")
        self.folder_entry.insert(0, chosen)
        self._apply_folder_entry()

    def _apply_folder_entry(self):
        folder = self.folder_entry.get().strip()
        if not folder:
            return
        self.backend.cfg["folder"] = folder
        self.backend.save_config()
        self._rescan_clicked()

    def _apply_port(self):
        raw = self.port_entry.get().strip()
        try:
            p = int(raw)
            if not (1024 <= p <= 65535):
                raise ValueError()
        except ValueError:
            self._update_progress("Port must be a number between 1024 and 65535.", -1.0)
            self.port_entry.delete(0, "end")
            self.port_entry.insert(0, str(self.backend.port()))
            return

        if p == self.backend.port() and self.backend.running:
            return
        was_running = self.backend.running or bool(self.backend.last_error)
        if self.backend.running:
            self.backend.stop_server()
        self.backend.cfg["port"] = p
        self.backend.save_config()
        if was_running:
            ok, _ = self.backend.start_server()
            if ok:
                self._update_progress(f"Server switched to port {p} ({self.backend.switch_url()})", -1.0)
        self._mark_dirty(False)

    def _toggle_startup(self):
        want = bool(self.startup_var.get())
        ok = set_startup_enabled(want)
        if ok:
            self._update_progress(f"Start with Windows: {'Enabled (starts minimized in tray)' if want else 'Disabled'}", -1.0)
        else:
            self._update_progress("Could not update Windows startup registry entry.", -1.0)
            self.startup_var.set(is_startup_enabled())

    def _toggle_tray_pref(self):
        self.backend.cfg["closeToTray"] = bool(self.tray_var.get())
        self.backend.save_config()

    def _allow_firewall(self):
        port = self.backend.port()
        cmd = (
            f'netsh advfirewall firewall delete rule name="Monolith NX PC Server" >nul 2>&1 & '
            f'netsh advfirewall firewall add rule name="Monolith NX PC Server" dir=in action=allow protocol=TCP localport={port}'
        )
        try:
            subprocess.Popen(
                ["powershell", "-NoProfile", "-Command", f'Start-Process cmd -Verb RunAs -ArgumentList \'/c {cmd}\''],
                creationflags=0x08000000,
            )
            self._update_progress(f"Requested Windows Firewall rule for TCP port {port}.", -1.0)
        except Exception as exc:
            self._update_progress(f"Firewall prompt failed: {exc}", -1.0)

    def _clear_log(self):
        self.log_box.configure(state="normal")
        self.log_box.delete("1.0", "end")
        self.log_box.configure(state="disabled")

    # ---------------- Periodic UI Refresh ----------------

    def _poll_ui(self):
        if self._quitting:
            return

        drained = []
        while True:
            try:
                drained.append(self._log_queue.get_nowait())
            except queue.Empty:
                break
        if drained:
            self.log_box.configure(state="normal")
            self.log_box.insert("end", "\n".join(drained) + "\n")
            self.log_box.see("end")
            self.log_box.configure(state="disabled")

        if self._progress_dirty:
            self._progress_dirty = False
            text, frac = self._progress_state
            if text:
                col = COL_GOLD if ("already in use" in text.lower() or "failed" in text.lower()) else COL_CYAN
                self.progress_label.configure(text=text, text_color=col)
            else:
                self.progress_label.configure(
                    text=f"Ready  •  Switch URL: {self.backend.switch_url()}",
                    text_color=COL_EMERALD if self.backend.running else COL_MUTED,
                )
            if 0.0 <= frac <= 1.0:
                self.progress_bar.set(frac)
                self.progress_bar.grid(row=1, column=0, sticky="ew", padx=12, pady=(0, 8))
            else:
                self.progress_bar.grid_forget()

        if self._install_dirty:
            self._install_dirty = False
            self._refresh_install_card()

        if self._kpi_dirty:
            self._kpi_dirty = False
            self._refresh_header_and_kpis()

        if self._list_dirty:
            self._list_dirty = False
            self._refresh_games_list()

        self.after(200, self._poll_ui)

    def _refresh_install_card(self):
        st = self.backend.get_install_state()
        status = st["status"]

        if status == "installing":
            pct = max(0.0, min(100.0, float(st["progress"])))
            self.install_card.configure(border_color=COL_CYAN)
            self.install_badge.configure(text="● INSTALLING", text_color=COL_CYAN, fg_color="#0e293b")
            self.install_title_lbl.configure(text=st["title"] or "Installing on Switch...", text_color=COL_TEXT)
            self.install_dismiss_btn.grid_forget()

            meta_parts = [f"{pct:.1f}%"]
            if st["totalBytes"] > 0:
                meta_parts.append(f"{format_bytes(st['doneBytes'])} / {format_bytes(st['totalBytes'])}")
            speed = float(st["speedMBs"])
            if speed > 0.05:
                meta_parts.append(f"{speed:.1f} MB/s")
                if st["totalBytes"] > st["doneBytes"]:
                    rem_mb = (st["totalBytes"] - st["doneBytes"]) / (1024.0 * 1024.0)
                    eta_sec = rem_mb / speed
                    if eta_sec < 86400:
                        meta_parts.append(f"ETA {format_duration(eta_sec)}")
            self.install_meta_lbl.configure(text="  •  ".join(meta_parts), text_color=COL_CYAN)

            stage_txt = st["stage"] or "Transferring to Switch..."
            if st["clientIp"]:
                stage_txt = f"{stage_txt}   (Switch: {st['clientIp']})"
            self.install_detail_lbl.configure(text=stage_txt, text_color=COL_MUTED)
            self.install_bar.configure(progress_color=COL_CYAN)
            self.install_bar.set(pct / 100.0)

        elif status == "done":
            self.install_card.configure(border_color=COL_EMERALD)
            self.install_badge.configure(text="✓ INSTALLED", text_color=COL_EMERALD, fg_color="#0c2d24")
            self.install_title_lbl.configure(text=st["title"] or "Install Complete", text_color=COL_TEXT)
            self.install_dismiss_btn.grid(row=0, column=3, padx=(0, 14), pady=(10, 4), sticky="e")

            elapsed = float(st["elapsedSec"])
            bits = []
            if st["totalBytes"] > 0:
                bits.append(format_bytes(st["totalBytes"]))
            if elapsed > 0.5:
                bits.append(f"in {format_duration(elapsed)}")
                if st["totalBytes"] > 0:
                    avg = (st["totalBytes"] / (1024.0 * 1024.0)) / elapsed
                    if avg > 0.05:
                        bits.append(f"avg {avg:.1f} MB/s")
            self.install_meta_lbl.configure(text="  •  ".join(bits) or "100%", text_color=COL_EMERALD)
            self.install_detail_lbl.configure(
                text="Install succeeded — ready to play on your Switch.", text_color=COL_EMERALD
            )
            self.install_bar.configure(progress_color=COL_EMERALD)
            self.install_bar.set(1.0)

        elif status == "failed":
            pct = max(0.0, min(100.0, float(st["progress"])))
            self.install_card.configure(border_color=COL_CRIMSON)
            self.install_badge.configure(text="✕ FAILED", text_color=COL_CRIMSON, fg_color="#35141b")
            self.install_title_lbl.configure(text=st["title"] or "Install Failed", text_color=COL_TEXT)
            self.install_dismiss_btn.grid(row=0, column=3, padx=(0, 14), pady=(10, 4), sticky="e")

            self.install_meta_lbl.configure(text=f"Stopped at {pct:.0f}%", text_color=COL_CRIMSON)
            reason = st["error"] or st["stage"] or "Transfer or storage error on Switch"
            self.install_detail_lbl.configure(text=f"Error: {reason}", text_color="#fca5a5")
            self.install_bar.configure(progress_color=COL_CRIMSON)
            self.install_bar.set(max(0.03, pct / 100.0))

        elif status == "cancelled":
            pct = max(0.0, min(100.0, float(st["progress"])))
            self.install_card.configure(border_color=COL_GOLD)
            self.install_badge.configure(text="■ CANCELLED", text_color=COL_GOLD, fg_color="#2d220d")
            self.install_title_lbl.configure(text=st["title"] or "Install Cancelled", text_color=COL_TEXT)
            self.install_dismiss_btn.grid(row=0, column=3, padx=(0, 14), pady=(10, 4), sticky="e")

            self.install_meta_lbl.configure(text=f"Stopped at {pct:.0f}%", text_color=COL_GOLD)
            self.install_detail_lbl.configure(text="Install was cancelled on the Switch.", text_color=COL_GOLD)
            self.install_bar.configure(progress_color=COL_GOLD)
            self.install_bar.set(max(0.03, pct / 100.0))

        else:
            self.install_card.configure(border_color=COL_BORDER)
            self.install_badge.configure(text="○ IDLE", text_color=COL_MUTED, fg_color="#151d30")
            self.install_title_lbl.configure(text="Switch Install Status — Waiting for Switch", text_color=COL_MUTED)
            self.install_dismiss_btn.grid_forget()
            self.install_meta_lbl.configure(text="", text_color=COL_MUTED)
            self.install_detail_lbl.configure(
                text="Start an install on your Switch to see live progress, transfer speed, and completion status here.",
                text_color=COL_MUTED,
            )
            self.install_bar.configure(progress_color="#334155")
            self.install_bar.set(0.0)

    def _refresh_header_and_kpis(self):
        if self.backend.running:
            self.status_badge.configure(text="● ONLINE", text_color=COL_EMERALD)
            self.toggle_btn.configure(text="Stop Server", fg_color=COL_CRIMSON, hover_color="#dc2626")
        elif self.backend.last_error:
            self.status_badge.configure(text="● PORT BUSY", text_color=COL_GOLD)
            self.toggle_btn.configure(text="Retry Start", fg_color=COL_GOLD, hover_color="#d97706", text_color="#05070c")
        else:
            self.status_badge.configure(text="○ STOPPED", text_color=COL_MUTED)
            self.toggle_btn.configure(text="Start Server", fg_color=COL_EMERALD, hover_color="#059669", text_color=COL_TEXT)

        url = self.backend.switch_url()
        self.url_entry.configure(state="normal")
        self.url_entry.delete(0, "end")
        self.url_entry.insert(0, url)
        self.url_entry.configure(state="readonly")

        with self.backend._lock:
            games = list(self.backend.catalog)
            tdb_count = len(self.backend.title_db)

        total_gb = sum(g["sizeGB"] for g in games)
        self.kpi_games.configure(text=str(len(games)))
        self.kpi_size.configure(text=f"{total_gb:.2f} GB")
        if self.backend.titledb_loading and tdb_count == 0:
            self.kpi_tdb.configure(text="Downloading...")
        else:
            self.kpi_tdb.configure(text=f"{tdb_count:,} titles")
        self.kpi_art.configure(text=f"{self.backend.cached_art_count()} files")

    def _get_thumb(self, tid: str):
        if not tid:
            return None
        if tid in self._thumb_cache:
            return self._thumb_cache[tid]
        fp = self.backend.art_cache_dir / f"{tid}_icon.jpg"
        if not fp.exists() or fp.stat().st_size <= 1024:
            return None
        try:
            im = make_rounded_thumb(fp, 42, 8)
            ctk_im = ctk.CTkImage(light_image=im, dark_image=im, size=(42, 42))
            self._thumb_cache[tid] = ctk_im
            return ctk_im
        except Exception:
            return None

    def _refresh_games_list(self):
        for child in self.games_scroll.winfo_children():
            child.destroy()

        query = (self.search_var.get() or "").strip().lower()
        with self.backend._lock:
            games = list(self.backend.catalog)

        if query:
            games = [
                g for g in games
                if query in g["title"].lower()
                or query in (g.get("baseId") or "").lower()
                or query in (g.get("genre") or "").lower()
            ]

        if not games:
            msg = (
                "No games match your filter."
                if query
                else f"No .nsp / .nsz / .xci / .xcz files found yet in:\n{self.backend.root_folder()}\n\nClick Browse... above to pick your Switch games folder."
            )
            ctk.CTkLabel(
                self.games_scroll, text=msg, font=ctk.CTkFont(size=13), text_color=COL_MUTED, justify="center"
            ).grid(row=0, column=0, pady=48, padx=20)
            return

        for idx, g in enumerate(games):
            row = ctk.CTkFrame(
                self.games_scroll, fg_color=COL_ROW, corner_radius=12, border_width=1, border_color=COL_BORDER
            )
            row.grid(row=idx, column=0, sticky="ew", padx=4, pady=4)
            row.grid_columnconfigure(1, weight=1)

            tid = g.get("artId") or g.get("baseId") or ""
            thumb = self._get_thumb(tid)
            if thumb:
                ctk.CTkLabel(row, image=thumb, text="").grid(row=0, column=0, rowspan=2, padx=(10, 12), pady=8)
            else:
                ph = ctk.CTkLabel(
                    row, text="NX", width=42, height=42, corner_radius=8,
                    fg_color="#1d2842", text_color=COL_CYAN, font=ctk.CTkFont(size=13, weight="bold")
                )
                ph.grid(row=0, column=0, rowspan=2, padx=(10, 12), pady=8)

            ctk.CTkLabel(
                row, text=g["title"], font=ctk.CTkFont(size=14, weight="bold"), text_color=COL_TEXT, anchor="w"
            ).grid(row=0, column=1, sticky="sw", pady=(8, 0))

            meta_bits = []
            if g.get("baseId"):
                meta_bits.append(g["baseId"])
            if g.get("publisher"):
                meta_bits.append(g["publisher"])
            if g.get("genre"):
                meta_bits.append(g["genre"])
            if g.get("releaseYear"):
                meta_bits.append(g["releaseYear"])
            ctk.CTkLabel(
                row, text="  •  ".join(meta_bits) or "Switch Title",
                font=ctk.CTkFont(size=11), text_color=COL_MUTED, anchor="w"
            ).grid(row=1, column=1, sticky="nw", pady=(0, 8))

            badges = ctk.CTkFrame(row, fg_color="transparent")
            badges.grid(row=0, column=2, rowspan=2, padx=(8, 14), pady=8)

            if g["hasBase"]:
                ctk.CTkLabel(
                    badges, text="BASE", font=ctk.CTkFont(size=10, weight="bold"),
                    fg_color="#2a2210", text_color=COL_GOLD, corner_radius=8, padx=8, pady=3
                ).pack(side="left", padx=3)
            if g["hasUpdate"]:
                ctk.CTkLabel(
                    badges, text="UPD", font=ctk.CTkFont(size=10, weight="bold"),
                    fg_color="#0e293b", text_color=COL_CYAN, corner_radius=8, padx=8, pady=3
                ).pack(side="left", padx=3)
            if g["dlcCount"] > 0:
                ctk.CTkLabel(
                    badges, text=f"{g['dlcCount']} DLC", font=ctk.CTkFont(size=10, weight="bold"),
                    fg_color="#0c2d24", text_color=COL_EMERALD, corner_radius=8, padx=8, pady=3
                ).pack(side="left", padx=3)

            ctk.CTkLabel(
                badges, text=f"{g['sizeGB']:.2f} GB", width=76, anchor="e",
                font=ctk.CTkFont(size=13, weight="bold"), text_color=COL_TEXT
            ).pack(side="left", padx=(10, 0))

    # ---------------- System Tray ----------------

    def _start_tray(self):
        try:
            tray_img = Image.open(self.logo_path).convert("RGBA") if self.logo_path.exists() else Image.new("RGBA", (64, 64), (245, 158, 11, 255))
            menu = pystray.Menu(
                pystray.MenuItem("Open Monolith PC Server", lambda _i, _m: self.after(0, self._restore_window), default=True),
                pystray.MenuItem("Rescan Games Folder", lambda _i, _m: self._rescan_clicked()),
                pystray.MenuItem("Copy Switch URL", lambda _i, _m: self.after(0, self._copy_url)),
                pystray.Menu.SEPARATOR,
                pystray.MenuItem("Quit", lambda _i, _m: self.after(0, self._quit_app)),
            )
            self._tray_icon = pystray.Icon("MonolithNXServer", tray_img, APP_NAME, menu)
            threading.Thread(target=self._tray_icon.run, daemon=True).start()
        except Exception:
            self._tray_icon = None

    def _restore_window(self):
        self.deiconify()
        self.lift()
        self.focus_force()

    def _on_close_request(self):
        if self.tray_var.get() and self._tray_icon is not None:
            self.withdraw()
        else:
            self._quit_app()

    def _quit_app(self):
        self._quitting = True
        self.backend.stop_server()
        if self._tray_icon is not None:
            try:
                self._tray_icon.stop()
            except Exception:
                pass
        self.destroy()


def main():
    start_min = "--minimized" in sys.argv
    app = MonolithServerApp(start_minimized=start_min)
    app.mainloop()


if __name__ == "__main__":
    main()
