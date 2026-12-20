#!/usr/bin/env python3
"""
Monolith NX — Home Network Switch Game Server (Grouped Base + Update + DLC)
Matches monolith_server.js: groups Base games, their highest Update, and all DLC
into ONE clean entry per game in /api/catalog.json.
"""

import argparse
import html
import json
import mimetypes
import os
import re
import socket
import struct
import threading
import time
import urllib.parse
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

SUPPORTED_EXTS = {'.nsp', '.nsz', '.xci', '.xcz'}
TID_REGEX = re.compile(r'(0100[0-9A-Fa-f]{12})')
VER_REGEX = re.compile(r'\[v(\d+)\]', re.IGNORECASE)

STATE = {'folder': '', 'port': 8099, 'games': [], 'lock': threading.Lock()}


def get_lan_ip():
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(('8.8.8.8', 80))
        ip = s.getsockname()[0]
        s.close()
        return ip
    except Exception:
        return '127.0.0.1'


def clean_title(filename):
    stem = os.path.splitext(filename)[0]
    stem = re.sub(r'\[[^\]]*\]', ' ', stem)
    stem = re.sub(r'\([^\)]*\)', ' ', stem)
    stem = re.sub(r'\b(UPD|UPDATE|PATCH|DLC|BASE|NSW|NSP|NSZ|XCI|v\d+(\.\d+)*)\b', ' ', stem, flags=re.IGNORECASE)
    stem = stem.replace('_', ' ').replace('.', ' ')
    stem = re.sub(r'\s+', ' ', stem).strip()
    return stem or filename


def sniff_title_id_from_nsp(filepath):
    try:
        with open(filepath, 'rb') as f:
            header = f.read(16)
            if len(header) < 16 or header[0:4] != b'PFS0':
                return ''
            file_count, str_table_size, _ = struct.unpack('<III', header[4:16])
            if file_count > 512 or str_table_size > 262144:
                return ''
            f.seek(16 + file_count * 24)
            str_table = f.read(str_table_size).decode('ascii', errors='ignore')
            for part in str_table.split('\x00'):
                if part.endswith('.tik') and len(part) >= 20:
                    cand = part[:16].upper()
                    if re.fullmatch(r'0100[0-9A-F]{12}', cand):
                        return cand
    except Exception:
        pass
    return ''


def classify_file(tid, filename):
    if tid and len(tid) == 16:
        suffix = tid[-3:].upper()
        if suffix == '000':
            return 'base', tid
        if suffix == '800':
            return 'update', tid[:-3] + '000'
        try:
            val = int(tid, 16)
            base_val = ((val & ~0xFFF) - 0x1000)
            return 'dlc', f'{base_val:016X}'
        except Exception:
            return 'dlc', tid
    low = filename.lower()
    if '[upd]' in low or 'update' in low or re.search(r'\[v[1-9]\d*\]', filename, re.IGNORECASE):
        return 'update', ''
    if '[dlc]' in low or ' dlc' in low:
        return 'dlc', ''
    return 'base', ''


def scan_folder(root_folder):
    raw_files = []
    if root_folder and os.path.isdir(root_folder):
        for dirpath, _, filenames in os.walk(root_folder):
            for fname in sorted(filenames):
                ext = os.path.splitext(fname)[1].lower()
                if ext not in SUPPORTED_EXTS:
                    continue
                full_path = os.path.join(dirpath, fname)
                try:
                    size = os.path.getsize(full_path)
                except OSError:
                    continue
                rel_path = os.path.relpath(full_path, root_folder).replace('\\', '/')
                m_tid = TID_REGEX.search(fname)
                tid = m_tid.group(1).upper() if m_tid else ''
                if not tid and ext == '.nsp':
                    tid = sniff_title_id_from_nsp(full_path)
                kind, base_id = classify_file(tid, fname)
                m_ver = VER_REGEX.search(fname)
                version = int(m_ver.group(1)) if m_ver else 0
                raw_files.append({
                    'id': tid, 'baseId': base_id, 'title': clean_title(fname),
                    'filename': fname, 'ext': ext.lstrip('.'), 'kind': kind,
                    'version': version, 'size': size,
                    'url': '/download/' + urllib.parse.quote(rel_path, safe='/'),
                })

    groups = {}
    for f in raw_files:
        key = f['baseId'] or ('NAME:' + f['title'].lower())
        if key not in groups:
            groups[key] = {'baseId': f['baseId'], 'title': f['title'], 'baseFile': None, 'updateFile': None, 'dlcFiles': []}
        g = groups[key]
        if f['kind'] == 'base':
            g['title'] = f['title']
            if not g['baseId'] and f['baseId']:
                g['baseId'] = f['baseId']
            if not g['baseFile'] or f['size'] > g['baseFile']['size']:
                g['baseFile'] = f
        elif f['kind'] == 'update':
            if not g['updateFile'] or f['version'] > g['updateFile']['version']:
                g['updateFile'] = f
        else:
            g['dlcFiles'].append(f)

    catalog = []
    for g in groups.values():
        files = []
        if g['baseFile']:
            files.append(g['baseFile'])
        if g['updateFile']:
            files.append(g['updateFile'])
        files.extend(g['dlcFiles'])
        total_size = sum(x['size'] for x in files)
        catalog.append({
            'baseId': g['baseId'] or '',
            'title': g['title'],
            'hasBase': bool(g['baseFile']),
            'hasUpdate': bool(g['updateFile']),
            'updateVersion': g['updateFile']['version'] if g['updateFile'] else 0,
            'dlcCount': len(g['dlcFiles']),
            'totalSize': total_size,
            'sizeGB': round(total_size / (1024 ** 3), 2),
            'files': [{'id': x['id'], 'kind': x['kind'], 'version': x['version'], 'size': x['size'], 'ext': x['ext'], 'url': x['url']} for x in files],
        })

    catalog.sort(key=lambda x: x['title'].lower())
    with STATE['lock']:
        STATE['games'] = catalog
    return catalog


class MonolithHandler(BaseHTTPRequestHandler):
    protocol_version = 'HTTP/1.1'

    def send_json(self, obj, status=HTTPStatus.OK):
        raw = json.dumps(obj, ensure_ascii=False, indent=2).encode('utf-8')
        self.send_response(status)
        self.send_header('Content-Type', 'application/json; charset=utf-8')
        self.send_header('Content-Length', str(len(raw)))
        self.send_header('Access-Control-Allow-Origin', '*')
        self.end_headers()
        self.wfile.write(raw)

    def do_GET(self):
        path = urllib.parse.urlparse(self.path).path
        if path == '/api/catalog.json':
            with STATE['lock']:
                self.send_json({'serverName': socket.gethostname(), 'ip': get_lan_ip(), 'port': STATE['port'], 'folder': STATE['folder'], 'count': len(STATE['games']), 'games': STATE['games']})
            return
        if path == '/api/rescan':
            self.send_json({'ok': True, 'count': len(scan_folder(STATE['folder']))})
            return
        if path.startswith('/download/'):
            rel = urllib.parse.unquote(path[len('/download/'):]).lstrip('/')
            root_real = os.path.realpath(STATE['folder'])
            target = os.path.realpath(os.path.join(root_real, rel))
            if not target.startswith(root_real) or not os.path.isfile(target):
                self.send_error(HTTPStatus.NOT_FOUND)
                return
            size = os.path.getsize(target)
            self.send_response(HTTPStatus.OK)
            self.send_header('Content-Type', mimetypes.guess_type(target)[0] or 'application/octet-stream')
            self.send_header('Content-Length', str(size))
            self.end_headers()
            with open(target, 'rb') as f:
                while True:
                    buf = f.read(512 * 1024)
                    if not buf:
                        break
                    self.wfile.write(buf)
            return
        self.send_error(HTTPStatus.NOT_FOUND)


def main():
    script_dir = os.path.dirname(os.path.abspath(__file__))
    cfg = {'folder': os.path.join(script_dir, 'games'), 'port': 8099}
    cfg_path = os.path.join(script_dir, 'config.json')
    if os.path.isfile(cfg_path):
        with open(cfg_path, 'r', encoding='utf-8') as f:
            cfg.update(json.load(f))
    parser = argparse.ArgumentParser()
    parser.add_argument('--dir', default=cfg['folder'])
    parser.add_argument('--port', type=int, default=cfg['port'])
    args = parser.parse_args()
    os.makedirs(args.dir, exist_ok=True)
    STATE['folder'] = os.path.abspath(args.dir)
    STATE['port'] = args.port
    games = scan_folder(STATE['folder'])
    print(f'Monolith NX Server: http://{get_lan_ip()}:{STATE["port"]} ({len(games)} grouped games)')
    ThreadingHTTPServer(('0.0.0.0', STATE['port']), MonolithHandler).serve_forever()


if __name__ == '__main__':
    main()
