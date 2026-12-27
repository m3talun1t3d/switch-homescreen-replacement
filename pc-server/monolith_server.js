#!/usr/bin/env node
/**
 * Switch Homescreen Replacement — Home Network Switch Game Server & Multi-Region TitleDB Proxy
 * - Scans your chosen PC folder for .nsp / .nsz / .xci / .xcz files,
 *   grouping Base + latest Update + DLC into ONE clean entry per game.
 * - Auto-downloads & caches blawar/titledb (US + GB + AU English databases)
 *   plus normalized title-name fallback matching so US, EU/AU, and JP/Asia
 *   Switch editions (like The Witcher 3 Complete Edition EU/AU) ALL get real
 *   Nintendo eShop descriptions, genres, release years, player counts,
 *   HD 16:9 widescreen banners, and HD box art over LAN.
 */

const fs = require('fs');
const http = require('http');
const os = require('os');
const path = require('path');

const SUPPORTED_EXTS = new Set(['.nsp', '.nsz', '.xci', '.xcz']);
const TID_REGEX = /(0100[0-9A-Fa-f]{12})/;
const VER_REGEX = /\[v(\d+)\]/i;

const SCRIPT_DIR = __dirname;
const CFG_PATH = path.join(SCRIPT_DIR, 'config.json');
const CACHE_DIR = path.join(SCRIPT_DIR, 'cache');
const ART_CACHE_DIR = path.join(CACHE_DIR, 'art');
const TITLEDB_SOURCES = [
  { key: 'us', file: 'titledb_us.json', url: 'https://raw.githubusercontent.com/blawar/titledb/master/US.en.json' },
  { key: 'gb', file: 'titledb_gb.json', url: 'https://raw.githubusercontent.com/blawar/titledb/master/GB.en.json' },
  { key: 'au', file: 'titledb_au.json', url: 'https://raw.githubusercontent.com/blawar/titledb/master/AU.en.json' },
];
const TITLEDB_MAX_AGE_MS = 7 * 24 * 60 * 60 * 1000; // Refresh weekly

let cfg = { folder: path.join(SCRIPT_DIR, 'games'), port: 8099 };
if (fs.existsSync(CFG_PATH)) {
  try { Object.assign(cfg, JSON.parse(fs.readFileSync(CFG_PATH, 'utf8'))); } catch (e) {}
}

for (let i = 2; i < process.argv.length; i++) {
  if (process.argv[i] === '--dir' && process.argv[i + 1]) cfg.folder = process.argv[++i];
  if (process.argv[i] === '--port' && process.argv[i + 1]) cfg.port = Number(process.argv[++i]) || 8099;
}

fs.mkdirSync(cfg.folder, { recursive: true });
fs.mkdirSync(ART_CACHE_DIR, { recursive: true });

const ROOT_FOLDER = path.resolve(cfg.folder);
let cachedCatalog = [];
const titleDbMap = new Map();   // UPPERCASE 16-char TID -> normalized record
const titleNameMap = new Map(); // normalized lowercase title -> best base-game record
let titleDbReady = false;
let titleDbLoading = false;

function getLanIp() {
  const nets = os.networkInterfaces();
  for (const name of Object.keys(nets)) {
    for (const net of nets[name] || []) {
      if (net.family === 'IPv4' && !net.internal) return net.address;
    }
  }
  return '127.0.0.1';
}

function normalizeLookupName(name) {
  if (!name) return '';
  return String(name)
    .toLowerCase()
    .replace(/[™®©]/g, '')
    .replace(/[—–\-:|•·/\\.,!?'"()\[\]]+/g, ' ')
    .replace(/\s+/g, ' ')
    .trim();
}

function stripEditionSuffix(norm) {
  return norm
    .replace(/\b(complete|definitive|deluxe|ultimate|goty|game of the year|standard|special|anniversary|remastered|hd|switch)\s*(edition|version|collection)?\b/g, ' ')
    .replace(/\s+/g, ' ')
    .trim();
}

function cleanDescription(text, intro) {
  let src = (typeof text === 'string' && text.trim()) ? text.trim() : '';
  if (!src && typeof intro === 'string' && intro.trim()) src = intro.trim();
  if (!src) return '';
  src = src
    .replace(/\r\n/g, '\n')
    .replace(/\n{2,}/g, ' ')
    .replace(/\n/g, ' ')
    .replace(/\s+/g, ' ')
    .trim();
  if (src.length > 420) {
    const cut = src.lastIndexOf(' ', 415);
    src = src.slice(0, cut > 200 ? cut : 415).trim() + '...';
  }
  return src;
}

function normalizeTitleDbEntry(raw) {
  if (!raw || !raw.id) return null;
  const tid = String(raw.id).toUpperCase().trim();
  if (!/^[0-9A-F]{16}$/.test(tid)) return null;

  const cats = Array.isArray(raw.category) ? raw.category.filter(Boolean).slice(0, 2) : [];
  const genre = cats.join(' • ');
  let releaseYear = '';
  if (raw.releaseDate) {
    const s = String(raw.releaseDate);
    if (s.length >= 4) releaseYear = s.slice(0, 4);
  }
  const players = Number(raw.numberOfPlayers) > 0 ? Number(raw.numberOfPlayers) : 0;
  const desc = cleanDescription(raw.description, raw.intro);
  const intro = typeof raw.intro === 'string' ? raw.intro.replace(/\s+/g, ' ').trim() : '';
  const screens = Array.isArray(raw.screenshots) ? raw.screenshots.filter(u => typeof u === 'string' && u.startsWith('http')) : [];

  return {
    id: tid,
    name: typeof raw.name === 'string' ? raw.name.replace(/[™®]/g, '').trim() : '',
    publisher: typeof raw.publisher === 'string' ? raw.publisher.trim() : '',
    description: desc,
    intro,
    genre,
    releaseYear,
    players,
    isBase: tid.endsWith('000'),
    bannerUrl: typeof raw.bannerUrl === 'string' && raw.bannerUrl.startsWith('http') ? raw.bannerUrl : '',
    iconUrl: typeof raw.iconUrl === 'string' && raw.iconUrl.startsWith('http') ? raw.iconUrl : '',
    screenshotUrl: screens[0] || '',
  };
}

function scoreEntry(rec) {
  if (!rec) return -1;
  return (rec.isBase ? 10 : 0) + (rec.description ? 5 : 0) + (rec.bannerUrl ? 3 : 0) + (rec.iconUrl ? 2 : 0) + (rec.genre ? 1 : 0);
}

function indexRecord(rec) {
  const existing = titleDbMap.get(rec.id);
  if (!existing || scoreEntry(rec) > scoreEntry(existing)) {
    titleDbMap.set(rec.id, rec);
  }
  if (rec.isBase && rec.name) {
    const k1 = normalizeLookupName(rec.name);
    if (k1) {
      const ex1 = titleNameMap.get(k1);
      if (!ex1 || scoreEntry(rec) > scoreEntry(ex1)) titleNameMap.set(k1, rec);
      const k2 = stripEditionSuffix(k1);
      if (k2 && k2.length >= 4 && k2 !== k1) {
        const ex2 = titleNameMap.get(k2);
        if (!ex2 || scoreEntry(rec) > scoreEntry(ex2)) titleNameMap.set(k2, rec);
      }
    }
  }
}

function loadTitleDbFile(filePath) {
  if (!fs.existsSync(filePath)) return false;
  try {
    const raw = JSON.parse(fs.readFileSync(filePath, 'utf8'));
    for (const val of Object.values(raw)) {
      const rec = normalizeTitleDbEntry(val);
      if (rec) indexRecord(rec);
    }
    return true;
  } catch (e) {
    console.warn(`  [TitleDB] Failed to parse ${path.basename(filePath)}: ${e.message}`);
    return false;
  }
}

function loadAllCachedTitleDbs() {
  titleDbMap.clear();
  titleNameMap.clear();
  let loadedFiles = 0;
  for (const src of TITLEDB_SOURCES) {
    const fp = path.join(CACHE_DIR, src.file);
    if (loadTitleDbFile(fp)) loadedFiles++;
  }
  titleDbReady = titleDbMap.size > 0;
  if (loadedFiles > 0) {
    console.log(`  [TitleDB] Indexed ${titleDbMap.size.toLocaleString()} Switch titles across ${loadedFiles} region DB(s).`);
  }
  return titleDbReady;
}

async function ensureTitleDbs() {
  if (titleDbLoading) return;
  titleDbLoading = true;
  try {
    let downloadedAny = false;
    for (const src of TITLEDB_SOURCES) {
      const fp = path.join(CACHE_DIR, src.file);
      let needsDownload = true;
      if (fs.existsSync(fp)) {
        const st = fs.statSync(fp);
        if (st.size > 1000000 && (Date.now() - st.mtimeMs < TITLEDB_MAX_AGE_MS)) {
          needsDownload = false;
        }
      }
      if (!needsDownload) continue;
      console.log(`  [TitleDB] Downloading ${src.key.toUpperCase()} Switch metadata (${src.file})...`);
      try {
        const resp = await fetch(src.url, { headers: { 'User-Agent': 'MonolithNX-Server/1.0' } });
        if (!resp.ok) throw new Error(`HTTP ${resp.status}`);
        const buf = Buffer.from(await resp.arrayBuffer());
        if (buf.length > 1000000) {
          const tmp = fp + '.tmp';
          fs.writeFileSync(tmp, buf);
          fs.renameSync(tmp, fp);
          loadTitleDbFile(fp);
          downloadedAny = true;
        }
      } catch (e) {
        console.warn(`  [TitleDB] ${src.key.toUpperCase()} download skipped: ${e.message}`);
      }
    }
    titleDbReady = titleDbMap.size > 0;
    if (downloadedAny) {
      console.log(`  [TitleDB] Multi-region index ready: ${titleDbMap.size.toLocaleString()} unique titles.`);
      scanFolder();
      prewarmCatalogArt();
    }
  } finally {
    titleDbLoading = false;
  }
}

function lookupTitleMeta(tidRaw, fallbackName) {
  if (tidRaw) {
    const tid = String(tidRaw).toUpperCase().trim();
    let rec = titleDbMap.get(tid);
    if (!rec && tid.length === 16) {
      rec = titleDbMap.get(tid.slice(0, 13) + '000');
    }
    if (rec && (rec.description || rec.bannerUrl || rec.iconUrl)) return rec;
  }

  // Smart normalized title-name fallback for multi-region / Asia / cartridge-only Title IDs
  if (fallbackName) {
    const k1 = normalizeLookupName(fallbackName);
    if (k1) {
      if (titleNameMap.has(k1)) return titleNameMap.get(k1);
      const k2 = stripEditionSuffix(k1);
      if (k2 && titleNameMap.has(k2)) return titleNameMap.get(k2);
      // Prefix fallback (e.g. "the witcher 3 wild hunt" matches "the witcher 3 wild hunt complete edition")
      if (k2 && k2.length >= 6) {
        for (const [key, val] of titleNameMap.entries()) {
          if (key.startsWith(k2) || k2.startsWith(key)) {
            if (key.length >= 6) return val;
          }
        }
      }
    }
  }

  return null;
}

function toPublicMeta(rec, requestedTid) {
  if (!rec) return null;
  return {
    id: requestedTid || rec.id,
    matchedId: rec.id,
    name: rec.name,
    publisher: rec.publisher,
    description: rec.description,
    intro: rec.intro,
    genre: rec.genre,
    releaseYear: rec.releaseYear,
    players: rec.players,
    hasBanner: Boolean(rec.bannerUrl || rec.screenshotUrl),
    hasIcon: Boolean(rec.iconUrl),
  };
}

async function getCachedArtFile(tidRaw, type, fallbackName) {
  const tid = String(tidRaw).toUpperCase().trim();
  if (!/^[0-9A-F]{16}$/.test(tid)) return null;
  const safeType = (type === 'icon' || type === 'screen') ? type : 'banner';
  const cachePath = path.join(ART_CACHE_DIR, `${tid}_${safeType}.jpg`);

  if (fs.existsSync(cachePath)) {
    const st = fs.statSync(cachePath);
    if (st.size > 1024) return cachePath;
  }

  const rec = lookupTitleMeta(tid, fallbackName);
  const candidates = [];
  if (safeType === 'banner') {
    if (rec && rec.bannerUrl) candidates.push(rec.bannerUrl);
    if (rec && rec.screenshotUrl) candidates.push(rec.screenshotUrl);
    candidates.push(`https://tinfoil.media/ti/${tid}/1280/720/`);
    if (rec && rec.id !== tid) candidates.push(`https://tinfoil.media/ti/${rec.id}/1280/720/`);
  } else if (safeType === 'screen') {
    if (rec && rec.screenshotUrl) candidates.push(rec.screenshotUrl);
    if (rec && rec.bannerUrl) candidates.push(rec.bannerUrl);
  } else {
    if (rec && rec.iconUrl) candidates.push(rec.iconUrl);
    candidates.push(`https://tinfoil.media/ti/${tid}/512/512/`);
    if (rec && rec.id !== tid) candidates.push(`https://tinfoil.media/ti/${rec.id}/512/512/`);
  }

  for (const url of candidates) {
    try {
      const resp = await fetch(url, {
        headers: { 'User-Agent': 'Mozilla/5.0 (compatible; MonolithNX/1.0)' },
        signal: AbortSignal.timeout(12000),
      });
      if (!resp.ok) continue;
      const ct = (resp.headers.get('content-type') || '').toLowerCase();
      if (!ct.includes('image/')) continue;
      const buf = Buffer.from(await resp.arrayBuffer());
      if (buf.length < 1024) continue;
      const tmp = cachePath + '.tmp';
      fs.writeFileSync(tmp, buf);
      fs.renameSync(tmp, cachePath);
      return cachePath;
    } catch (e) {
      // Try next fallback URL
    }
  }
  return null;
}

function cleanTitle(filename) {
  let stem = filename.replace(/\.[^.]+$/, '');
  stem = stem.replace(/\[[^\]]*\]/g, ' ').replace(/\([^)]*\)/g, ' ');
  stem = stem.replace(/\b(UPD|UPDATE|PATCH|DLC|BASE|NSW|NSP|NSZ|XCI|v\d+(\.\d+)*)\b/gi, ' ');
  stem = stem.replace(/[_.]+/g, ' ').replace(/\s+/g, ' ').trim();
  return stem || filename;
}

function sniffTitleIdFromNsp(filepath) {
  try {
    const fd = fs.openSync(filepath, 'r');
    const hdr = Buffer.alloc(16);
    fs.readSync(fd, hdr, 0, 16, 0);
    if (hdr.toString('ascii', 0, 4) !== 'PFS0') { fs.closeSync(fd); return ''; }
    const count = hdr.readUInt32LE(4);
    const strLen = hdr.readUInt32LE(8);
    if (count > 512 || strLen > 262144) { fs.closeSync(fd); return ''; }
    const strBuf = Buffer.alloc(strLen);
    fs.readSync(fd, strBuf, 0, strLen, 16 + count * 24);
    fs.closeSync(fd);
    for (const p of strBuf.toString('ascii').split('\0')) {
      if (p.endsWith('.tik') && p.length >= 20) {
        const cand = p.slice(0, 16).toUpperCase();
        if (/^0100[0-9A-F]{12}$/.test(cand)) return cand;
      }
    }
  } catch (e) {}
  return '';
}

function classifyFile(tid, filename) {
  if (tid && tid.length === 16) {
    const suffix = tid.slice(-3).toUpperCase();
    if (suffix === '000') return { kind: 'base', baseId: tid };
    if (suffix === '800') return { kind: 'update', baseId: tid.slice(0, -3) + '000' };
    try {
      const val = BigInt('0x' + tid);
      const base = (val & ~0xFFFn) - 0x1000n;
      return { kind: 'dlc', baseId: base.toString(16).toUpperCase().padStart(16, '0') };
    } catch (e) {
      return { kind: 'dlc', baseId: tid };
    }
  }
  const low = filename.toLowerCase();
  if (low.includes('[upd]') || low.includes('update') || /\[v[1-9]\d*\]/i.test(filename)) {
    return { kind: 'update', baseId: '' };
  }
  if (low.includes('[dlc]') || low.includes(' dlc')) {
    return { kind: 'dlc', baseId: '' };
  }
  return { kind: 'base', baseId: '' };
}

function walkDir(dir, out) {
  let entries = [];
  try { entries = fs.readdirSync(dir, { withFileTypes: true }); } catch (e) { return; }
  for (const ent of entries) {
    const full = path.join(dir, ent.name);
    if (ent.isDirectory()) {
      walkDir(full, out);
    } else if (ent.isFile()) {
      const ext = path.extname(ent.name).toLowerCase();
      if (!SUPPORTED_EXTS.has(ext)) continue;
      let stat;
      try { stat = fs.statSync(full); } catch (e) { continue; }

      const rel = path.relative(ROOT_FOLDER, full).split(path.sep).join('/');
      const mTid = ent.name.match(TID_REGEX);
      let tid = mTid ? mTid[1].toUpperCase() : '';
      if (!tid && ext === '.nsp') tid = sniffTitleIdFromNsp(full);

      const { kind, baseId } = classifyFile(tid, ent.name);
      const mVer = ent.name.match(VER_REGEX);
      const version = mVer ? Number(mVer[1]) : 0;

      out.push({
        id: tid,
        baseId,
        title: cleanTitle(ent.name),
        filename: ent.name,
        ext: ext.slice(1),
        kind,
        version,
        size: stat.size,
        url: '/download/' + rel.split('/').map(encodeURIComponent).join('/'),
      });
    }
  }
}

function scanFolder() {
  const rawFiles = [];
  walkDir(ROOT_FOLDER, rawFiles);

  const groups = new Map();
  for (const f of rawFiles) {
    const key = f.baseId || ('NAME:' + f.title.toLowerCase());
    if (!groups.has(key)) {
      groups.set(key, {
        baseId: f.baseId,
        title: f.title,
        baseFile: null,
        updateFile: null,
        dlcFiles: [],
      });
    }
    const g = groups.get(key);
    if (f.kind === 'base') {
      g.title = f.title;
      if (!g.baseId && f.baseId) g.baseId = f.baseId;
      if (!g.baseFile || f.size > g.baseFile.size) g.baseFile = f;
    } else if (f.kind === 'update') {
      if (!g.updateFile || f.version > g.updateFile.version) g.updateFile = f;
    } else {
      g.dlcFiles.push(f);
    }
  }

  const catalog = [];
  for (const g of groups.values()) {
    const files = [];
    if (g.baseFile) files.push(g.baseFile);
    if (g.updateFile) files.push(g.updateFile);
    for (const d of g.dlcFiles) files.push(d);

    const totalSize = files.reduce((s, x) => s + x.size, 0);
    const meta = lookupTitleMeta(g.baseId, g.title);
    const artId = g.baseId || (meta ? meta.id : '');
    catalog.push({
      baseId: g.baseId || '',
      artId,
      title: (meta && meta.name) ? meta.name : g.title,
      publisher: meta ? meta.publisher : '',
      genre: meta ? meta.genre : '',
      releaseYear: meta ? meta.releaseYear : '',
      players: meta ? meta.players : 0,
      description: meta ? meta.description : '',
      hasBase: Boolean(g.baseFile),
      hasUpdate: Boolean(g.updateFile),
      updateVersion: g.updateFile ? g.updateFile.version : 0,
      dlcCount: g.dlcFiles.length,
      totalSize,
      sizeGB: Number((totalSize / (1024 ** 3)).toFixed(2)),
      files: files.map(x => ({
        id: x.id,
        kind: x.kind,
        version: x.version,
        size: x.size,
        ext: x.ext,
        url: x.url,
      })),
    });
  }

  catalog.sort((a, b) => a.title.localeCompare(b.title));
  cachedCatalog = catalog;
  return catalog;
}

let artPrewarming = false;
async function prewarmCatalogArt() {
  if (artPrewarming || !cachedCatalog.length) return;
  artPrewarming = true;
  try {
    const queue = [];
    for (const g of cachedCatalog) {
      const tid = g.artId || g.baseId;
      if (!tid || !/^[0-9A-F]{16}$/.test(tid)) continue;
      for (const type of ['banner', 'icon']) {
        const fp = path.join(ART_CACHE_DIR, `${tid}_${type}.jpg`);
        if (!fs.existsSync(fp) || fs.statSync(fp).size <= 1024) {
          queue.push({ tid, type, title: g.title });
        }
      }
    }
    if (!queue.length) return;
    console.log(`  [Artwork] Pre-downloading ${queue.length} banner/box-art image(s) for PC catalog...`);
    let downloaded = 0;
    const workers = Array.from({ length: 3 }, async () => {
      while (queue.length > 0) {
        const job = queue.shift();
        if (!job) break;
        const ok = await getCachedArtFile(job.tid, job.type, job.title);
        if (ok) downloaded++;
      }
    });
    await Promise.all(workers);
    console.log(`  [Artwork] Cached ${downloaded} artwork asset(s) in cache/art/ for instant Switch Install browsing.`);
  } finally {
    artPrewarming = false;
  }
}

function escHtml(s) {
  return String(s).replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
}

const server = http.createServer(async (req, res) => {
  const u = new URL(req.url, `http://${req.headers.host || 'localhost'}`);
  res.setHeader('Access-Control-Allow-Origin', '*');
  if (req.method === 'OPTIONS') { res.writeHead(204); res.end(); return; }

  // 1. Grouped Home Network Game Catalog
  if (u.pathname === '/api/catalog.json') {
    const payload = JSON.stringify({
      serverName: os.hostname(),
      ip: getLanIp(),
      port: cfg.port,
      folder: ROOT_FOLDER,
      titleDbCount: titleDbMap.size,
      count: cachedCatalog.length,
      games: cachedCatalog,
    }, null, 2);
    res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-cache' });
    res.end(payload);
    return;
  }

  // 2. Single Title Metadata Lookup: GET /api/meta/<TID>?name=<optionalGameName>
  if (u.pathname.startsWith('/api/meta/')) {
    const tid = decodeURIComponent(u.pathname.slice('/api/meta/'.length)).replace(/[^0-9A-Fa-f]/g, '').toUpperCase();
    const fallbackName = u.searchParams.get('name') || '';
    const rec = lookupTitleMeta(tid, fallbackName);
    if (!rec) {
      res.writeHead(404, { 'Content-Type': 'application/json; charset=utf-8' });
      res.end(JSON.stringify({ found: false, id: tid }));
      return;
    }
    res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'public, max-age=86400' });
    res.end(JSON.stringify(Object.assign({ found: true }, toPublicMeta(rec, tid))));
    return;
  }

  // 3. Batch Metadata Lookup: GET /api/meta?ids=TID1,TID2,...
  if (u.pathname === '/api/meta') {
    const idsParam = u.searchParams.get('ids') || '';
    const ids = idsParam.split(',').map(x => x.trim().toUpperCase()).filter(x => /^[0-9A-F]{16}$/.test(x));
    const titles = {};
    for (const id of ids) {
      const rec = lookupTitleMeta(id, '');
      if (rec) titles[id] = toPublicMeta(rec, id);
    }
    res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8' });
    res.end(JSON.stringify({ ready: titleDbReady, count: Object.keys(titles).length, titles }));
    return;
  }

  // 4. HD Box Art & Widescreen Hero Banner Proxy/Cache: GET /api/art/<TID>?type=banner|icon|screen&name=<optionalName>
  if (u.pathname.startsWith('/api/art/')) {
    const tid = decodeURIComponent(u.pathname.slice('/api/art/'.length)).replace(/[^0-9A-Fa-f]/g, '').toUpperCase();
    const type = (u.searchParams.get('type') || 'banner').toLowerCase();
    const fallbackName = u.searchParams.get('name') || '';
    const artFile = await getCachedArtFile(tid, type, fallbackName);
    if (!artFile) {
      res.writeHead(404, { 'Content-Type': 'text/plain' });
      res.end('Artwork not found');
      return;
    }
    const stat = fs.statSync(artFile);
    res.writeHead(200, {
      'Content-Type': 'image/jpeg',
      'Content-Length': stat.size,
      'Cache-Control': 'public, max-age=604800',
    });
    fs.createReadStream(artFile).pipe(res);
    return;
  }

  if (u.pathname === '/api/rescan') {
    const list = scanFolder();
    prewarmCatalogArt();
    res.writeHead(200, { 'Content-Type': 'application/json' });
    res.end(JSON.stringify({ ok: true, count: list.length, titleDbCount: titleDbMap.size }));
    return;
  }

  if (u.pathname === '/api/install-status' && req.method === 'POST') {
    let body = '';
    req.on('data', chunk => { if (body.length < 32768) body += chunk; });
    req.on('end', () => {
      try {
        const d = JSON.parse(body || '{}');
        const ev = String(d.event || 'progress').toLowerCase();
        const title = d.title || 'Switch Title';
        if (ev === 'start') console.log(`[Install] Started: ${title}`);
        else if (ev === 'done') console.log(`[Install OK] Completed: ${title}`);
        else if (ev === 'cancelled') console.log(`[Install] Cancelled: ${title}`);
        else if (ev === 'failed') console.log(`[Install FAILED] ${title} - ${d.error || d.stage || 'Unknown error'}`);
      } catch {}
      res.writeHead(200, { 'Content-Type': 'application/json' });
      res.end('{"ok":true}');
    });
    return;
  }

  if (u.pathname.startsWith('/download/')) {
    const rel = decodeURIComponent(u.pathname.slice('/download/'.length)).replace(/^\/+/, '');
    const target = path.resolve(ROOT_FOLDER, rel);
    if (!target.startsWith(ROOT_FOLDER) || !fs.existsSync(target) || !fs.statSync(target).isFile()) {
      res.writeHead(404); res.end('File not found'); return;
    }
    const total = fs.statSync(target).size;
    let start = 0, end = total - 1, status = 200;
    const range = req.headers.range;
    if (range && range.startsWith('bytes=')) {
      const [sStr, eStr] = range.slice(6).split(',')[0].split('-');
      if (sStr) start = parseInt(sStr, 10);
      if (eStr) end = Math.min(parseInt(eStr, 10), total - 1);
      if (Number.isNaN(start) || Number.isNaN(end) || start > end || start >= total) {
        res.writeHead(416); res.end(); return;
      }
      status = 206;
    }
    const headers = {
      'Content-Type': 'application/octet-stream',
      'Accept-Ranges': 'bytes',
      'Content-Length': (end - start) + 1,
    };
    if (status === 206) headers['Content-Range'] = `bytes ${start}-${end}/${total}`;
    res.writeHead(status, headers);
    if (req.method === 'HEAD') { res.end(); return; }
    fs.createReadStream(target, { start, end, highWaterMark: 512 * 1024 }).pipe(res);
    return;
  }

  if (u.pathname === '/' || u.pathname === '/index.html') {
    const ip = getLanIp();
    const rows = cachedCatalog.length
      ? cachedCatalog.map(g => {
          const parts = [];
          if (g.hasBase) parts.push('Base');
          if (g.hasUpdate) parts.push(`Update v${g.updateVersion}`);
          if (g.dlcCount > 0) parts.push(`${g.dlcCount} DLC`);
          return `<tr><td><strong>${escHtml(g.title)}</strong>${g.genre ? `<div style="color:#94a3b8;font-size:12px">${escHtml(g.genre)}${g.releaseYear ? ' • ' + escHtml(g.releaseYear) : ''}</div>` : ''}</td><td>${escHtml(g.baseId || 'Auto')}</td><td>${parts.join(' + ')}</td><td>${g.sizeGB.toFixed(2)} GB</td></tr>`;
        }).join('')
      : `<tr><td colspan="4" style="color:#94a3b8;padding:20px;">No game files found yet in <code>${escHtml(ROOT_FOLDER)}</code>.</td></tr>`;
    const html = `<!DOCTYPE html><html><head><meta charset="UTF-8"><title>Switch Homescreen Replacement — PC Game & Metadata Server</title><style>body{background:#05070c;color:#fff;font-family:-apple-system,Segoe UI,sans-serif;padding:30px;max-width:980px;margin:0 auto}.card{background:#0e1320;border:1px solid rgba(255,255,255,.12);border-radius:16px;padding:22px;margin-bottom:18px}table{width:100%;border-collapse:collapse;margin-top:10px}th,td{text-align:left;padding:10px 12px;border-bottom:1px solid rgba(255,255,255,.08);font-size:14px}th{color:#94a3b8;text-transform:uppercase;font-size:11px;letter-spacing:1px}.btn{background:#f59e0b;color:#05070c;border:none;padding:9px 18px;border-radius:20px;font-weight:800;cursor:pointer}</style></head><body><div class="card"><h1 style="margin:0 0 8px">Switch Homescreen Replacement — Home Network Game &amp; Metadata Server</h1><div>Switch URL: <strong style="color:#38bdf8">http://${ip}:${cfg.port}</strong> &nbsp;•&nbsp; Folder: <strong style="color:#f59e0b">${escHtml(ROOT_FOLDER)}</strong> &nbsp;•&nbsp; TitleDB: <strong style="color:#10b981">${titleDbMap.size.toLocaleString()} titles (US/GB/AU)</strong></div><div style="margin-top:12px"><button class="btn" onclick="fetch('/api/rescan').then(()=>location.reload())">↻ Refresh Folder</button></div></div><div class="card"><div style="font-weight:800">Grouped Switch Games (${cachedCatalog.length})</div><table><thead><tr><th>Game</th><th>Title ID</th><th>Available Content</th><th>Total Size</th></tr></thead><tbody>${rows}</tbody></table></div></body></html>`;
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' });
    res.end(html);
    return;
  }

  res.writeHead(404);
  res.end('Not found');
});

loadAllCachedTitleDbs();
scanFolder();
server.listen(cfg.port, '0.0.0.0', () => {
  const ip = getLanIp();
  console.log('============================================================');
  console.log('  SWITCH HOMESCREEN REPLACEMENT — GAME SERVER & METADATA PROXY');
  console.log(`  Shared Folder : ${ROOT_FOLDER}`);
  console.log(`  Games Found   : ${cachedCatalog.length} grouped titles`);
  console.log(`  TitleDB Cache : ${titleDbMap.size.toLocaleString()} titles (US + GB + AU)`);
  console.log(`  Switch URL    : http://${ip}:${cfg.port}`);
  console.log('============================================================');
  ensureTitleDbs().then(() => prewarmCatalogArt());
  if (titleDbReady) prewarmCatalogArt();
});
