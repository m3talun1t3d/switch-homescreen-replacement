#include "installer.hpp"
#include "config.hpp"

#include <arpa/inet.h>
#include <curl/curl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zstd.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <sstream>

namespace monolith {

namespace {

constexpr const char* INSTALL_ACTIVE_FLAG = "sdmc:/monolith/install_active.flag";

// Embedded sleek dark-obsidian Monolith HTML Web Uploader served at http://<switch-ip>:8080/
static const char* EMBEDDED_WEB_UPLOADER_HTML = R"HTML(<!DOCTYPE html>
<html lang="en"><head><meta charset="UTF-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Switch Homescreen Replacement — Web Game Installer</title>
<style>
body{margin:0;min-height:100vh;background:radial-gradient(circle at 20% 0%,#10192e 0%,#05070c 60%);color:#fff;font-family:-apple-system,Segoe UI,Roboto,sans-serif;padding:28px 20px}
.wrap{max-width:760px;margin:0 auto;display:flex;flex-direction:column;gap:18px}
.card{background:rgba(14,19,32,.92);border:1px solid rgba(255,255,255,.12);border-radius:18px;padding:22px}
.drop{border:2px dashed rgba(245,158,11,.55);background:rgba(245,158,11,.06);border-radius:16px;padding:34px 18px;text-align:center;cursor:pointer}
.drop:hover{border-color:#f59e0b;background:rgba(245,158,11,.13)}
.btn{background:#f59e0b;color:#05070c;border:none;padding:11px 22px;border-radius:26px;font-weight:900;font-size:14px;cursor:pointer}
.bar{height:8px;background:rgba(255,255,255,.12);border-radius:4px;overflow:hidden;margin-top:8px}
.fill{height:100%;background:linear-gradient(90deg,#38bdf8,#f59e0b);width:0%;transition:width .25s}
</style></head><body><div class="wrap">
<div class="card"><h1 style="margin:0 0 6px;font-size:22px">Switch Homescreen Replacement — Send Games Over Wi-Fi</h1>
<div style="color:rgba(248,250,252,.7);font-size:13.5px">Drop any .nsp, .nsz, .xci, or .xcz game file below. Your Switch installs it directly.</div></div>
<div class="card"><div class="drop" onclick="document.getElementById('f').click()" ondragover="event.preventDefault()" ondrop="event.preventDefault();sendFiles(event.dataTransfer.files)">
<div style="font-size:30px;margin-bottom:6px">⬆</div><div style="font-size:16px;font-weight:900">Drop .NSP / .NSZ / .XCI Files Here</div>
<div style="font-size:12.5px;color:#94a3b8;margin:4px 0 14px">or click to pick files from your PC / phone</div>
<button type="button" class="btn">Choose Files</button></div>
<input id="f" type="file" multiple style="display:none" onchange="sendFiles(this.files)">
<div id="up" style="margin-top:14px;font-size:13.5px;color:#38bdf8"></div>
<div class="bar"><div class="fill" id="bar"></div></div></div>
<div class="card"><div style="font-weight:900;margin-bottom:8px">Switch Install Queue</div><div id="q" style="font-size:13px;color:#cbd5e1">Checking status...</div></div>
</div><script>
function sendFiles(files){if(!files||!files.length)return;const f=files[0];const xhr=new XMLHttpRequest();
xhr.open('POST','/upload?name='+encodeURIComponent(f.name));
xhr.upload.onprogress=e=>{if(e.lengthComputable){const p=Math.round(e.loaded/e.total*100);document.getElementById('up').textContent='Uploading '+f.name+' ('+p+'%)';document.getElementById('bar').style.width=p+'%';}};
xhr.onload=()=>{document.getElementById('up').textContent='Uploaded '+f.name+' — installing on Switch!';refresh();};
xhr.onerror=()=>{document.getElementById('up').textContent='Upload failed — check Wi-Fi connection.';};
xhr.send(f);}
function refresh(){fetch('/api/status').then(r=>r.json()).then(d=>{document.getElementById('q').innerHTML=d.jobs.length?d.jobs.map(j=>'<div><b>'+j.title+'</b> — '+j.stage+' ('+Math.round(j.progress)+'%)</div>').join(''):'Ready for Wi-Fi installs.';}).catch(()=>{});}
setInterval(refresh,2000);refresh();
</script></body></html>)HTML";

// PFS0 (NSP / NSZ) binary structures
constexpr u32 MAGIC_PFS0 = 0x30534650; // "PFS0"
constexpr u32 MAGIC_HFS0 = 0x30534648; // "HFS0"

struct Pfs0Header {
    u32 magic;
    u32 fileCount;
    u32 strTableSize;
    u32 reserved;
};

struct Pfs0FileEntry {
    u64 dataOffset;
    u64 dataSize;
    u32 strOffset;
    u32 reserved;
};

struct Hfs0FileEntry {
    u64 dataOffset;
    u64 dataSize;
    u32 strOffset;
    u32 hashedSize;
    u64 padding;
    u8  hash[0x20];
};
static_assert(sizeof(Hfs0FileEntry) == 0x40, "Hfs0FileEntry must be 0x40 bytes");

struct ContainerEntry {
    std::string name;
    u64 absOffset = 0; // Offset from start of NSP/NSZ/XCI/XCZ file
    u64 size = 0;
};

// NCZ (compressed NCA inside .nsz / .xcz) binary structures
constexpr u64 NCZ_SECTION_MAGIC = 0x4E544345535A434EULL; // "NCZSECTN"
constexpr u64 NCZ_BLOCK_MAGIC   = 0x4B434F4C425A434EULL; // "NCZBLOCK"
constexpr u64 NCZ_HEADER_SIZE   = 0x4000ULL;

struct NczHeader {
    u64 magic;
    u64 total_sections;
};
static_assert(sizeof(NczHeader) == 16, "NczHeader must be 16 bytes");

struct NczSection {
    u64 offset;
    u64 size;
    u64 crypto_type; // 0/1 = plain, 3/4 = AES-128-CTR
    u64 padding;
    u8  key[0x10];
    u8  counter[0x10];
};
static_assert(sizeof(NczSection) == 64, "NczSection must be 64 bytes");

struct NczBlockHeader {
    u64 magic;
    u8  version;
    u8  type;
    u8  padding;
    u8  block_size_exponent;
    u32 total_blocks;
    u64 decompressed_size;
};
static_assert(sizeof(NczBlockHeader) == 24, "NczBlockHeader must be 24 bytes");

// Horizon OS Packaged Content Meta header (0x20 bytes)
struct PackagedContentMetaHeader {
    u64 title_id;
    u32 version;
    u8  type;
    u8  pad0;
    u16 extended_header_size;
    u16 content_count;
    u16 content_meta_count;
    u8  attributes;
    u8  storage_id;
    u8  install_type;
    u8  committed;
    u32 required_system_version;
    u32 pad1;
};
static_assert(sizeof(PackagedContentMetaHeader) == 0x20, "PackagedContentMetaHeader must be 0x20 bytes");

// Horizon OS NS ContentStorageRecord (24 bytes, HOS 20+ / Sphaira compatible)
struct NsContentStorageRecord {
    NcmContentMetaKey key;
    u8 storage_id;
    u8 pad[7];
};
static_assert(sizeof(NsContentStorageRecord) == 24, "NsContentStorageRecord must be 24 bytes");

// RAII Hardware Speed Booster: WLAN priority + 1785 MHz CPU boost during installs
class InstallSpeedBoost {
public:
    InstallSpeedBoost() {
        appletSetWirelessPriorityMode(AppletWirelessPriorityMode_OptimizedForWlan);
        if (R_SUCCEEDED(clkrstInitialize())) {
            m_clkrstInit = true;
            if (R_SUCCEEDED(clkrstOpenSession(&m_cpuSession, PcvModuleId_CpuBus, 3))) {
                m_sessionOpen = true;
                clkrstGetClockRate(&m_cpuSession, &m_origHz);
                if (m_origHz == 0) m_origHz = 1020000000;
                clkrstSetClockRate(&m_cpuSession, 1785000000); // 1.785 GHz max boost for Zstd + Wi-Fi + NCM!
            }
        }
    }
    ~InstallSpeedBoost() {
        if (m_sessionOpen) {
            clkrstSetClockRate(&m_cpuSession, m_origHz);
            clkrstCloseSession(&m_cpuSession);
        }
        if (m_clkrstInit) {
            clkrstExit();
        }
        appletSetWirelessPriorityMode(AppletWirelessPriorityMode_Default);
    }
private:
    bool m_clkrstInit = false;
    bool m_sessionOpen = false;
    ClkrstSession m_cpuSession {};
    u32 m_origHz = 1020000000;
};

// ES ticket import (service "es", cmd 1 = ImportTicket)
Result esImportTicketRaw(const void* tikBuf, size_t tikSize, const void* certBuf, size_t certSize) {
    Service esSrv {};
    Result rc = smGetService(&esSrv, "es");
    if (R_FAILED(rc)) return rc;
    rc = serviceDispatch(&esSrv, 1,
        .buffer_attrs = {
            SfBufferAttr_HipcMapAlias | SfBufferAttr_In,
            SfBufferAttr_HipcMapAlias | SfBufferAttr_In,
        },
        .buffers = {
            { tikBuf, tikSize },
            { certBuf, certSize },
        }
    );
    serviceClose(&esSrv);
    return rc;
}

// NS IApplicationManagerInterface helpers (HOS 3.0.0 - 23.6.0 compatible)
Result nsOpenAppMan(Service& outSrv, bool& outShouldClose) {
    outShouldClose = false;
    if (hosversionAtLeast(3, 0, 0)) {
        Result rc = nsGetApplicationManagerInterface(&outSrv);
        if (R_SUCCEEDED(rc)) outShouldClose = true;
        return rc;
    }
    outSrv = *nsGetServiceSession_ApplicationManagerInterface();
    return 0;
}

Result nsListRecords(Service& srv, u64 tid, std::vector<NsContentStorageRecord>& out) {
    s32 count = 0;
    Result rc = nsCountApplicationContentMeta(tid, &count);
    if (R_FAILED(rc) || count <= 0) {
        out.clear();
        return 0;
    }
    out.resize(static_cast<size_t>(count));
    struct {
        u64 offset;
        u64 tid;
    } in { 0, tid };
    s32 read = 0;
    rc = serviceDispatchInOut(&srv, 17, in, read,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers = { { out.data(), out.size() * sizeof(NsContentStorageRecord) } });
    if (R_SUCCEEDED(rc) && read >= 0 && static_cast<size_t>(read) <= out.size()) {
        out.resize(static_cast<size_t>(read));
    } else {
        out.clear();
    }
    return rc;
}

Result nsPushMergedApplicationRecord(u64 baseTid, const NcmContentMetaKey& newKey, NcmStorageId storageId) {
    Service appMan {};
    bool shouldClose = false;
    Result rc = nsOpenAppMan(appMan, shouldClose);
    if (R_FAILED(rc)) return rc;

    std::vector<NsContentStorageRecord> records;
    nsListRecords(appMan, baseTid, records);

    records.erase(
        std::remove_if(records.begin(), records.end(), [&](const NsContentStorageRecord& r) {
            return r.key.id == newKey.id && r.key.type == newKey.type;
        }),
        records.end()
    );

    NsContentStorageRecord rec {};
    rec.key = newKey;
    rec.storage_id = static_cast<u8>(storageId);
    records.push_back(rec);

    const struct {
        u8 last_modified_event;
        u8 pad[7];
        u64 tid;
    } in { 3 /* Installed */, {0}, baseTid };

    rc = serviceDispatchIn(&appMan, 16, in,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers = { { records.data(), records.size() * sizeof(NsContentStorageRecord) } });

    serviceDispatchIn(&appMan, 404, baseTid); // InvalidateApplicationControlCache
    if (shouldClose) serviceClose(&appMan);
    return rc;
}

u64 getBaseTitleId(u64 id, u8 metaType) {
    if (metaType == NcmContentMetaType_Patch) return id ^ 0x800ULL;
    if (metaType == NcmContentMetaType_AddOnContent || metaType == NcmContentMetaType_DataPatch) {
        return (id ^ 0x1000ULL) & ~0xFFFULL;
    }
    return id;
}

bool hexToContentId(const std::string& hex32, NcmContentId& out) {
    if (hex32.size() < 32) return false;
    for (int i = 0; i < 16; ++i) {
        unsigned int byteVal = 0;
        if (std::sscanf(hex32.c_str() + i * 2, "%2x", &byteVal) != 1) return false;
        out.c[i] = static_cast<u8>(byteVal);
    }
    return true;
}

std::string contentIdToHex(const NcmContentId& id) {
    char buf[33] {};
    for (int i = 0; i < 16; ++i) {
        std::snprintf(buf + i * 2, 3, "%02x", id.c[i]);
    }
    return std::string(buf);
}

bool endsWithIgnoreCase(const std::string& s, const std::string& suf) {
    if (s.size() < suf.size()) return false;
    size_t off = s.size() - suf.size();
    for (size_t i = 0; i < suf.size(); ++i) {
        char a = s[off + i], b = suf[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

std::string jsonEscapeStatus(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n' || c == '\r' || c == '\t') out += ' ';
        else if (c >= 0x20) out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string extractPcBaseUrl(const std::string& url) {
    if (url.empty()) return "";
    size_t pos = url.find("/download/");
    if (pos != std::string::npos && pos > 7) {
        return url.substr(0, pos);
    }
    size_t scheme = url.find("://");
    if (scheme == std::string::npos) return "";
    size_t slash = url.find('/', scheme + 3);
    return (slash == std::string::npos) ? url : url.substr(0, slash);
}

size_t discardWriteCb(void*, size_t size, size_t nmemb, void*) {
    return size * nmemb;
}

// Best-effort lightweight telemetry ping to the PC Server GUI (/api/install-status)
void postInstallStatus(const std::string& pcBaseUrl,
                       const InstallJob& snap,
                       const char* eventName,
                       const std::string& errMsg = "") {
    if (pcBaseUrl.empty()) return;
    CURL* curl = curl_easy_init();
    if (!curl) return;

    std::ostringstream js;
    js << "{\"event\":\"" << eventName << "\""
       << ",\"jobId\":\"" << jsonEscapeStatus(snap.id) << "\""
       << ",\"title\":\"" << jsonEscapeStatus(snap.title) << "\""
       << ",\"stage\":\"" << jsonEscapeStatus(snap.stageText) << "\""
       << ",\"progress\":" << snap.progress
       << ",\"speedMBs\":" << snap.speedMBs
       << ",\"doneBytes\":" << snap.doneBytes
       << ",\"totalBytes\":" << snap.totalBytes
       << ",\"error\":\"" << jsonEscapeStatus(errMsg) << "\"}";
    std::string body = js.str();
    std::string endpoint = pcBaseUrl + "/api/install-status";

    struct curl_slist* hdrs = nullptr;
    hdrs = curl_slist_append(hdrs, "Content-Type: application/json");

    curl_easy_setopt(curl, CURLOPT_URL, endpoint.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hdrs);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, discardWriteCb);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 800L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 1200L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_perform(curl);

    curl_slist_free_all(hdrs);
    curl_easy_cleanup(curl);
}

// High-speed TCP socket options for Switch BSD stack (2 MB recv window + TCP_NODELAY)
int curlSockOptCb(void*, curl_socket_t curlfd, curlsocktype) {
    int rcvBuf = 2 * 1024 * 1024;
    setsockopt(curlfd, SOL_SOCKET, SO_RCVBUF, &rcvBuf, sizeof(rcvBuf));
    int nodelay = 1;
    setsockopt(curlfd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    return CURL_SOCKOPT_OK;
}

struct SmallBufCtx {
    std::vector<u8>* dst = nullptr;
    const std::atomic<bool>* running = nullptr;
    const std::atomic<bool>* cancel = nullptr;
};

size_t smallBufWriteCb(void* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* ctx = static_cast<SmallBufCtx*>(userdata);
    if (!ctx->running->load() || ctx->cancel->load()) return 0;
    size_t bytes = size * nmemb;
    const auto* p = static_cast<const u8*>(ptr);
    ctx->dst->insert(ctx->dst->end(), p, p + bytes);
    return bytes;
}

bool fetchSmallRange(CURL* curl,
                     const std::string& httpUrl,
                     FILE* localFile,
                     u64 offset,
                     u64 length,
                     std::vector<u8>& out,
                     const std::atomic<bool>& running,
                     const std::atomic<bool>& cancel) {
    out.clear();
    if (length == 0) return true;
    if (localFile) {
        out.resize(static_cast<size_t>(length));
        if (fseeko(localFile, static_cast<off_t>(offset), SEEK_SET) != 0) return false;
        size_t got = std::fread(out.data(), 1, static_cast<size_t>(length), localFile);
        out.resize(got);
        return got > 0;
    }

    out.reserve(static_cast<size_t>(length));
    char rangeBuf[64];
    std::snprintf(rangeBuf, sizeof(rangeBuf), "%llu-%llu",
                  static_cast<unsigned long long>(offset),
                  static_cast<unsigned long long>(offset + length - 1));

    SmallBufCtx ctx { &out, &running, &cancel };
    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, httpUrl.c_str());
    curl_easy_setopt(curl, CURLOPT_RANGE, rangeBuf);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, smallBufWriteCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_SOCKOPTFUNCTION, curlSockOptCb);
    curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 512L * 1024L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 20L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    return (res == CURLE_OK) && (httpCode == 206 || httpCode == 200) && !out.empty();
}

// Parse either a PFS0 (NSP/NSZ) or XCI/XCZ secure HFS0 partition directly via HTTP Range!
bool parseContainerEntries(CURL* curl,
                           const std::string& httpUrl,
                           FILE* localFile,
                           std::vector<ContainerEntry>& outEntries,
                           const std::atomic<bool>& running,
                           const std::atomic<bool>& cancel,
                           std::string& outErr) {
    outEntries.clear();
    std::vector<u8> probe;
    if (!fetchSmallRange(curl, httpUrl, localFile, 0, 65536, probe, running, cancel) ||
        probe.size() < sizeof(Pfs0Header)) {
        outErr = cancel.load() ? "Cancelled by user" : "Cannot reach PC server (check Wi-Fi/URL)";
        return false;
    }

    Pfs0Header hdr {};
    std::memcpy(&hdr, probe.data(), sizeof(hdr));

    // Case 1: PFS0 container (.nsp / .nsz)
    if (hdr.magic == MAGIC_PFS0) {
        if (hdr.fileCount == 0 || hdr.fileCount > 4096) {
            outErr = "Invalid PFS0 file count";
            return false;
        }
        u64 dataBase = sizeof(Pfs0Header) + static_cast<u64>(hdr.fileCount) * sizeof(Pfs0FileEntry) + hdr.strTableSize;
        if (probe.size() < dataBase) {
            if (!fetchSmallRange(curl, httpUrl, localFile, 0, dataBase, probe, running, cancel) || probe.size() < dataBase) {
                outErr = cancel.load() ? "Cancelled by user" : "Failed reading full PFS0 table";
                return false;
            }
        }
        const auto* rawEntries = reinterpret_cast<const Pfs0FileEntry*>(probe.data() + sizeof(Pfs0Header));
        const char* strTable   = reinterpret_cast<const char*>(probe.data() + sizeof(Pfs0Header) + hdr.fileCount * sizeof(Pfs0FileEntry));
        outEntries.reserve(hdr.fileCount);
        for (u32 i = 0; i < hdr.fileCount; ++i) {
            if (rawEntries[i].strOffset >= hdr.strTableSize) continue;
            ContainerEntry ce;
            ce.name      = std::string(strTable + rawEntries[i].strOffset);
            ce.absOffset = dataBase + rawEntries[i].dataOffset;
            ce.size      = rawEntries[i].dataSize;
            outEntries.push_back(std::move(ce));
        }
        return !outEntries.empty();
    }

    // Case 2: XCI / XCZ container (HFS0 root at 0xF000 or 0x10000 -> "secure" HFS0 partition)
    auto readHfs0At = [&](u64 hfsOff, std::vector<ContainerEntry>& dst) -> bool {
        dst.clear();
        std::vector<u8> hbuf;
        if (!fetchSmallRange(curl, httpUrl, localFile, hfsOff, 65536, hbuf, running, cancel) ||
            hbuf.size() < sizeof(Pfs0Header)) {
            return false;
        }
        Pfs0Header hh {};
        std::memcpy(&hh, hbuf.data(), sizeof(hh));
        if (hh.magic != MAGIC_HFS0 || hh.fileCount == 0 || hh.fileCount > 4096) return false;
        u64 hBase = sizeof(Pfs0Header) + static_cast<u64>(hh.fileCount) * sizeof(Hfs0FileEntry) + hh.strTableSize;
        if (hbuf.size() < hBase) {
            if (!fetchSmallRange(curl, httpUrl, localFile, hfsOff, hBase, hbuf, running, cancel) || hbuf.size() < hBase) {
                return false;
            }
        }
        const auto* ents = reinterpret_cast<const Hfs0FileEntry*>(hbuf.data() + sizeof(Pfs0Header));
        const char* strs = reinterpret_cast<const char*>(hbuf.data() + sizeof(Pfs0Header) + hh.fileCount * sizeof(Hfs0FileEntry));
        for (u32 i = 0; i < hh.fileCount; ++i) {
            if (ents[i].strOffset >= hh.strTableSize) continue;
            ContainerEntry ce;
            ce.name      = std::string(strs + ents[i].strOffset);
            ce.absOffset = hfsOff + hBase + ents[i].dataOffset;
            ce.size      = ents[i].dataSize;
            dst.push_back(std::move(ce));
        }
        return !dst.empty();
    };

    std::vector<ContainerEntry> rootParts;
    if (!readHfs0At(0xF000ULL, rootParts) && !readHfs0At(0x10000ULL, rootParts)) {
        outErr = "Unsupported or corrupted container header";
        return false;
    }

    for (const auto& part : rootParts) {
        if (part.name == "secure") {
            if (readHfs0At(part.absOffset, outEntries)) {
                return true;
            }
            outErr = "Failed to read XCI secure partition";
            return false;
        }
    }

    outErr = "No secure partition found in XCI/XCZ";
    return false;
}

// Parallel Double-Buffered Streaming Pipeline (4 x 2 MB = 8 MB RAM ring buffer)
struct StreamChunk {
    std::vector<u8> data;
    u64 offset = 0;
};

struct ParallelNcaPipe {
    static constexpr size_t CHUNK_SIZE = 2 * 1024 * 1024; // 2 MB NCM write bursts
    static constexpr size_t MAX_QUEUED = 4;               // 8 MB in-flight buffer

    std::mutex mtx;
    std::condition_variable cvNotEmpty;
    std::condition_variable cvNotFull;
    std::deque<StreamChunk> queue;
    std::vector<u8> staging;
    u64 nextOffset = 0;
    bool eof = false;
    std::atomic<bool> failed{false};
    Result writeRc = 0;

    // Progress telemetry (tracks raw network/file bytes for accurate % & MB/s)
    u64* globalNetBytes = nullptr;
    std::chrono::steady_clock::time_point lastTick;
    u64 lastNetBytes = 0;
    const std::atomic<bool>* running = nullptr;
    const std::atomic<bool>* cancel = nullptr;
    std::function<void(u64 netBytes, float speedMBs)> onProgress;

    void pushStagingLocked(std::unique_lock<std::mutex>& lk) {
        if (staging.empty()) return;
        cvNotFull.wait(lk, [&]() {
            return queue.size() < MAX_QUEUED || failed.load() || !running->load() || cancel->load();
        });
        if (failed.load() || !running->load() || cancel->load()) return;

        StreamChunk ch;
        ch.offset = nextOffset;
        nextOffset += staging.size();
        ch.data.swap(staging);
        staging.reserve(CHUNK_SIZE);
        queue.push_back(std::move(ch));
        cvNotEmpty.notify_one();
    }

    bool appendOutputBytes(const u8* ptr, size_t len) {
        if (failed.load() || !running->load() || cancel->load()) return false;
        size_t pos = 0;
        while (pos < len) {
            size_t space = CHUNK_SIZE - staging.size();
            size_t take = std::min(space, len - pos);
            staging.insert(staging.end(), ptr + pos, ptr + pos + take);
            pos += take;
            if (staging.size() >= CHUNK_SIZE) {
                std::unique_lock<std::mutex> lk(mtx);
                pushStagingLocked(lk);
                if (failed.load() || !running->load() || cancel->load()) return false;
            }
        }
        return true;
    }

    void recordNetworkProgress(size_t bytes) {
        if (!globalNetBytes) return;
        *globalNetBytes += bytes;
        auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - lastTick).count();
        if (dt >= 0.35) {
            float speed = static_cast<float>((static_cast<double>(*globalNetBytes - lastNetBytes) / (1024.0 * 1024.0)) / dt);
            lastTick = now;
            lastNetBytes = *globalNetBytes;
            if (onProgress) onProgress(*globalNetBytes, speed);
        }
    }

    void finishProducer() {
        std::unique_lock<std::mutex> lk(mtx);
        if (!failed.load() && running->load() && !cancel->load()) {
            pushStagingLocked(lk);
        }
        eof = true;
        cvNotEmpty.notify_all();
    }
};

// Streaming NCZ Decompressor + ARMv8 Hardware AES-128-CTR Re-Encryptor!
// Supports BOTH solid Zstd streams and NCZBLOCK block-compressed files directly from HTTP Range!
struct NczStreamDecoder {
    ParallelNcaPipe* pipe = nullptr;
    std::vector<NczSection> sections;
    bool hasBlocks = false;
    u64 blockDecompSize = 0;
    u64 totalDecompSize = 0;
    std::vector<u32> blockCompSizes;

    ZSTD_DCtx* dctx = nullptr;
    std::vector<u8> outBuf;

    // Output (decompressed NCA) cursor & active AES-128-CTR section state
    u64 ncaWriteOff = NCZ_HEADER_SIZE;
    size_t secCursor = 0;
    int activeSecIdx = -1;
    Aes128CtrContext aesCtx {};
    bool aesActive = false;

    // Block-mode input tracking
    size_t curBlockIdx = 0;
    u64 curBlockCompRead = 0;
    u64 totalDecompProduced = 0;

    std::string error;

    NczStreamDecoder() = default;
    ~NczStreamDecoder() {
        if (dctx) ZSTD_freeDCtx(dctx);
    }

    bool init(ParallelNcaPipe* p,
              std::vector<NczSection> secs,
              bool blocksMode,
              u64 blkSize,
              u64 totDecomp,
              std::vector<u32> blkSizes) {
        pipe = p;
        sections = std::move(secs);
        std::sort(sections.begin(), sections.end(), [](const NczSection& a, const NczSection& b) {
            return a.offset < b.offset;
        });
        secCursor = 0;
        hasBlocks = blocksMode;
        blockDecompSize = blkSize;
        totalDecompSize = totDecomp;
        blockCompSizes = std::move(blkSizes);

        dctx = ZSTD_createDCtx();
        if (!dctx) {
            error = "Zstd out of memory";
            return false;
        }
        // Allow up to 1 GB window log (matches Sphaira) — our MonolithMenu has 384 MB heap
        ZSTD_DCtx_setParameter(dctx, ZSTD_d_windowLogMax, 28);
        outBuf.resize(std::max<size_t>(ZSTD_DStreamOutSize(), 256 * 1024));
        return true;
    }

    // Re-encrypts decompressed plaintext according to NCZSECTN table using hardware ARMv8 AES-128-CTR
    // and pushes directly into the parallel NCM write pipeline!
    bool emitPlaintext(u8* data, size_t len) {
        size_t pos = 0;
        while (pos < len) {
            // Monotonic O(1) cursor lookup (critical for large BKTR patch NCAs with 8,000+ sections!)
            while (secCursor < sections.size() &&
                   ncaWriteOff >= sections[secCursor].offset + sections[secCursor].size) {
                secCursor++;
            }

            int secIdx = -1;
            u64 nextSecStart = UINT64_MAX;
            if (secCursor < sections.size()) {
                u64 sStart = sections[secCursor].offset;
                u64 sEnd   = sStart + sections[secCursor].size;
                if (ncaWriteOff >= sStart && ncaWriteOff < sEnd) {
                    secIdx = static_cast<int>(secCursor);
                } else {
                    nextSecStart = sStart;
                }
            }

            if (secIdx < 0) {
                // Unencrypted gap outside any listed section
                size_t chunk = static_cast<size_t>(std::min<u64>(len - pos, nextSecStart - ncaWriteOff));
                if (!pipe->appendOutputBytes(data + pos, chunk)) return false;
                ncaWriteOff += chunk;
                pos += chunk;
                activeSecIdx = -1;
                aesActive = false;
                continue;
            }

            const auto& sec = sections[secIdx];
            if (secIdx != activeSecIdx) {
                activeSecIdx = secIdx;
                aesActive = (sec.crypto_type >= 3);
                if (aesActive) {
                    u8 ctr[16] {};
                    std::memcpy(ctr, sec.counter, 8);
                    u64 blk = __builtin_bswap64(ncaWriteOff >> 4);
                    std::memcpy(ctr + 8, &blk, 8);
                    aes128CtrContextCreate(&aesCtx, sec.key, ctr);
                }
            }

            u64 secRem = (sec.offset + sec.size) - ncaWriteOff;
            size_t chunk = static_cast<size_t>(std::min<u64>(len - pos, secRem));
            if (aesActive) {
                aes128CtrCrypt(&aesCtx, data + pos, data + pos, chunk);
            }
            if (!pipe->appendOutputBytes(data + pos, chunk)) return false;
            ncaWriteOff += chunk;
            pos += chunk;
        }
        return true;
    }

    bool decompressSpan(const u8* inData, size_t inLen, bool blockFinished) {
        ZSTD_inBuffer input { inData, inLen, 0 };
        while (true) {
            if (pipe->failed.load() || !pipe->running->load() || pipe->cancel->load()) return false;
            ZSTD_outBuffer output { outBuf.data(), outBuf.size(), 0 };
            size_t prevPos = input.pos;
            size_t res = ZSTD_decompressStream(dctx, &output, &input);
            if (ZSTD_isError(res)) {
                error = std::string("Zstd error: ") + ZSTD_getErrorName(res);
                return false;
            }
            if (output.pos > 0) {
                totalDecompProduced += output.pos;
                if (!emitPlaintext(outBuf.data(), output.pos)) return false;
            }
            if (input.pos < input.size) {
                if (input.pos == prevPos && output.pos == 0) {
                    error = "Zstd stream stalled";
                    return false;
                }
                continue;
            }
            if (output.pos == output.size && res > 0) {
                continue;
            }
            break;
        }
        if (blockFinished) {
            ZSTD_DCtx_reset(dctx, ZSTD_reset_session_only);
        }
        return true;
    }

    bool feedCompressed(const u8* ptr, size_t len) {
        if (pipe->failed.load() || !pipe->running->load() || pipe->cancel->load()) return false;

        if (!hasBlocks) {
            return decompressSpan(ptr, len, false);
        }

        // NCZBLOCK mode: respect exact per-block boundaries and uncompressed passthrough blocks!
        size_t pos = 0;
        while (pos < len && curBlockIdx < blockCompSizes.size()) {
            u64 blkCompSz = blockCompSizes[curBlockIdx];
            u64 blkRem = blkCompSz - curBlockCompRead;
            size_t take = static_cast<size_t>(std::min<u64>(len - pos, blkRem));

            // Expected decompressed size for this block (last block may be smaller than 2^exp)
            u64 expectedBlkDecomp = blockDecompSize;
            if (curBlockIdx + 1 == blockCompSizes.size() && totalDecompSize > curBlockIdx * blockDecompSize) {
                expectedBlkDecomp = totalDecompSize - (curBlockIdx * blockDecompSize);
            }
            bool isCompressed = (blkCompSz < expectedBlkDecomp);
            bool blkDone = (curBlockCompRead + take == blkCompSz);

            if (isCompressed) {
                if (!decompressSpan(ptr + pos, take, blkDone)) return false;
            } else {
                // Uncompressed block (nicoboss/nsz #79): copy to mutable buffer, encrypt & emit!
                std::vector<u8> tmp(ptr + pos, ptr + pos + take);
                totalDecompProduced += take;
                if (!emitPlaintext(tmp.data(), tmp.size())) return false;
            }

            pos += take;
            curBlockCompRead += take;
            if (blkDone) {
                curBlockIdx++;
                curBlockCompRead = 0;
            }
        }
        return true;
    }
};

struct RawCurlCtx {
    ParallelNcaPipe* pipe = nullptr;
};

size_t rawCurlWriteCb(void* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* ctx = static_cast<RawCurlCtx*>(userdata);
    size_t bytes = size * nmemb;
    ctx->pipe->recordNetworkProgress(bytes);
    if (!ctx->pipe->appendOutputBytes(static_cast<const u8*>(ptr), bytes)) return 0;
    return bytes;
}

struct NczCurlCtx {
    NczStreamDecoder* dec = nullptr;
};

size_t nczCurlWriteCb(void* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* ctx = static_cast<NczCurlCtx*>(userdata);
    size_t bytes = size * nmemb;
    ctx->dec->pipe->recordNetworkProgress(bytes);
    if (!ctx->dec->feedCompressed(static_cast<const u8*>(ptr), bytes)) return 0;
    return bytes;
}

int pipeCurlProgCb(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto* pipe = static_cast<ParallelNcaPipe*>(clientp);
    if (pipe->failed.load() || !pipe->running->load() || pipe->cancel->load()) return 1;
    return 0;
}

// Unified streaming installer for BOTH raw .nca and Zstd-compressed .ncz entries!
bool streamContentToStorage(CURL* curl,
                            const std::string& httpUrl,
                            FILE* localFile,
                            const ContainerEntry& entry,
                            bool isNcz,
                            NcmContentStorage& cs,
                            const NcmContentId& contentId,
                            u64& globalNetBytes,
                            const std::atomic<bool>& running,
                            const std::atomic<bool>& cancel,
                            const std::function<void(u64, float)>& onProgress,
                            std::string& outErr) {
    // Skip if already installed in NcmContentStorage
    bool hasContent = false;
    if (R_SUCCEEDED(ncmContentStorageHas(&cs, &hasContent, &contentId)) && hasContent) {
        globalNetBytes += entry.size;
        if (onProgress) onProgress(globalNetBytes, 0.0f);
        return true;
    }

    // For .ncz, read the 0x4000 NCA header + NCZSECTN table (+ optional NCZBLOCK table) first!
    std::vector<u8> nczPrefix;
    std::vector<NczSection> nczSections;
    bool hasBlocks = false;
    u64 blockDecompSize = 0;
    u64 blockTotalDecomp = 0;
    std::vector<u32> blockCompSizes;
    u64 streamStartRel = 0;
    u64 placeholderSize = entry.size;

    if (isNcz) {
        // Read 0x4000 header + NczHeader (16 bytes)
        if (!fetchSmallRange(curl, httpUrl, localFile, entry.absOffset, NCZ_HEADER_SIZE + sizeof(NczHeader),
                             nczPrefix, running, cancel) ||
            nczPrefix.size() < NCZ_HEADER_SIZE + sizeof(NczHeader)) {
            outErr = cancel.load() ? "Cancelled by user" : "Failed reading NCZ header";
            return false;
        }
        NczHeader nh {};
        std::memcpy(&nh, nczPrefix.data() + NCZ_HEADER_SIZE, sizeof(nh));
        // Large BKTR sparse update NCAs (e.g. Witcher 3) can have 8,000+ crypto subsections
        if (nh.magic != NCZ_SECTION_MAGIC || nh.total_sections == 0 || nh.total_sections > 262144) {
            outErr = "Invalid NCZSECTN header";
            return false;
        }

        u64 secTableBytes = nh.total_sections * sizeof(NczSection);
        std::vector<u8> secAndBlk;
        u64 probeLen = secTableBytes + sizeof(NczBlockHeader);
        if (!fetchSmallRange(curl, httpUrl, localFile, entry.absOffset + NCZ_HEADER_SIZE + sizeof(NczHeader),
                             probeLen, secAndBlk, running, cancel) ||
            secAndBlk.size() < secTableBytes) {
            outErr = cancel.load() ? "Cancelled by user" : "Failed reading NCZ section table";
            return false;
        }

        nczSections.resize(static_cast<size_t>(nh.total_sections));
        std::memcpy(nczSections.data(), secAndBlk.data(), static_cast<size_t>(secTableBytes));

        placeholderSize = NCZ_HEADER_SIZE;
        for (const auto& s : nczSections) {
            placeholderSize = std::max(placeholderSize, s.offset + s.size);
        }

        streamStartRel = NCZ_HEADER_SIZE + sizeof(NczHeader) + secTableBytes;

        // Check for optional NCZBLOCK header right after sections
        if (secAndBlk.size() >= secTableBytes + sizeof(NczBlockHeader)) {
            NczBlockHeader bh {};
            std::memcpy(&bh, secAndBlk.data() + secTableBytes, sizeof(bh));
            if (bh.magic == NCZ_BLOCK_MAGIC) {
                if (bh.version != 2 || bh.type != 1 || bh.total_blocks == 0 ||
                    bh.block_size_exponent < 14 || bh.block_size_exponent > 32) {
                    outErr = "Unsupported NCZBLOCK format";
                    return false;
                }
                hasBlocks = true;
                blockDecompSize  = 1ULL << bh.block_size_exponent;
                blockTotalDecomp = bh.decompressed_size;
                u64 blkSizesBytes = static_cast<u64>(bh.total_blocks) * sizeof(u32);
                std::vector<u8> rawBlkSizes;
                if (!fetchSmallRange(curl, httpUrl, localFile,
                                     entry.absOffset + streamStartRel + sizeof(NczBlockHeader),
                                     blkSizesBytes, rawBlkSizes, running, cancel) ||
                    rawBlkSizes.size() < blkSizesBytes) {
                    outErr = cancel.load() ? "Cancelled by user" : "Failed reading NCZ block table";
                    return false;
                }
                blockCompSizes.resize(bh.total_blocks);
                std::memcpy(blockCompSizes.data(), rawBlkSizes.data(), static_cast<size_t>(blkSizesBytes));
                streamStartRel += sizeof(NczBlockHeader) + blkSizesBytes;
                placeholderSize = std::max(placeholderSize, NCZ_HEADER_SIZE + bh.decompressed_size);
            }
        }
        globalNetBytes += streamStartRel;
    }

    // Verify free space for this NCA before creating placeholder
    s64 freeSpace = 0;
    if (R_SUCCEEDED(ncmContentStorageGetFreeSpaceSize(&cs, &freeSpace)) &&
        freeSpace > 0 && static_cast<u64>(freeSpace) < placeholderSize + (16ULL * 1024 * 1024)) {
        char spBuf[96];
        std::snprintf(spBuf, sizeof(spBuf), "Not enough space (need %.2f GB, free %.2f GB)",
                      static_cast<double>(placeholderSize) / (1024.0 * 1024.0 * 1024.0),
                      static_cast<double>(freeSpace) / (1024.0 * 1024.0 * 1024.0));
        outErr = spBuf;
        return false;
    }

    NcmPlaceHolderId phId {};
    Result rc = ncmContentStorageGeneratePlaceHolderId(&cs, &phId);
    if (R_FAILED(rc)) {
        outErr = "Failed to generate NCM placeholder";
        return false;
    }
    ncmContentStorageDeletePlaceHolder(&cs, &phId);
    rc = ncmContentStorageCreatePlaceHolder(&cs, &contentId, &phId, static_cast<s64>(placeholderSize));
    if (R_FAILED(rc)) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "Storage placeholder failed (0x%08X)", rc);
        outErr = buf;
        return false;
    }

    // For NCZ, write the 0x4000-byte unencrypted NCA header first!
    if (isNcz) {
        rc = ncmContentStorageWritePlaceHolder(&cs, &phId, 0, nczPrefix.data(), NCZ_HEADER_SIZE);
        if (R_FAILED(rc)) {
            ncmContentStorageDeletePlaceHolder(&cs, &phId);
            char buf[64];
            std::snprintf(buf, sizeof(buf), "Header write failed (0x%08X)", rc);
            outErr = buf;
            return false;
        }
    }

    ParallelNcaPipe pipe;
    pipe.staging.reserve(ParallelNcaPipe::CHUNK_SIZE);
    pipe.nextOffset     = isNcz ? NCZ_HEADER_SIZE : 0;
    pipe.globalNetBytes = &globalNetBytes;
    pipe.lastTick       = std::chrono::steady_clock::now();
    pipe.lastNetBytes   = globalNetBytes;
    pipe.running        = &running;
    pipe.cancel         = &cancel;
    pipe.onProgress     = onProgress;

    NczStreamDecoder nczDec;
    if (isNcz) {
        if (!nczDec.init(&pipe, std::move(nczSections), hasBlocks, blockDecompSize, blockTotalDecomp, std::move(blockCompSizes))) {
            ncmContentStorageDeletePlaceHolder(&cs, &phId);
            outErr = nczDec.error;
            return false;
        }
    }

    // Consumer thread flushes 2 MB blocks to NcmContentStorage concurrently with network + Zstd!
    std::thread writer([&]() {
        u64 writtenTotal = isNcz ? NCZ_HEADER_SIZE : 0;
        while (true) {
            StreamChunk ch;
            {
                std::unique_lock<std::mutex> lk(pipe.mtx);
                pipe.cvNotEmpty.wait(lk, [&]() {
                    return !pipe.queue.empty() || pipe.eof || pipe.failed.load() || !running.load() || cancel.load();
                });
                if (pipe.failed.load() || !running.load() || cancel.load()) break;
                if (pipe.queue.empty()) {
                    if (pipe.eof) break;
                    continue;
                }
                ch = std::move(pipe.queue.front());
                pipe.queue.pop_front();
                pipe.cvNotFull.notify_one();
            }

            Result wrc = ncmContentStorageWritePlaceHolder(&cs, &phId, ch.offset, ch.data.data(), ch.data.size());
            if (R_FAILED(wrc)) {
                pipe.writeRc = wrc;
                pipe.failed.store(true);
                pipe.cvNotFull.notify_all();
                break;
            }
            writtenTotal += ch.data.size();
        }
        if (writtenTotal != placeholderSize && !pipe.failed.load() && running.load() && !cancel.load()) {
            pipe.failed.store(true);
        }
    });

    u64 streamAbsStart = entry.absOffset + streamStartRel;
    u64 streamBytes    = entry.size - streamStartRel;
    bool producerOk    = false;

    if (streamBytes == 0) {
        producerOk = true;
    } else if (localFile) {
        if (fseeko(localFile, static_cast<off_t>(streamAbsStart), SEEK_SET) == 0) {
            std::vector<u8> rbuf(1024 * 1024);
            u64 rem = streamBytes;
            producerOk = true;
            while (rem > 0 && running.load() && !cancel.load() && !pipe.failed.load()) {
                size_t want = static_cast<size_t>(std::min<u64>(rbuf.size(), rem));
                size_t got = std::fread(rbuf.data(), 1, want, localFile);
                if (got != want) { producerOk = false; break; }
                pipe.recordNetworkProgress(got);
                bool ok = isNcz ? nczDec.feedCompressed(rbuf.data(), got)
                                : pipe.appendOutputBytes(rbuf.data(), got);
                if (!ok) { producerOk = false; break; }
                rem -= got;
            }
        }
    } else {
        char rangeBuf[64];
        std::snprintf(rangeBuf, sizeof(rangeBuf), "%llu-%llu",
                      static_cast<unsigned long long>(streamAbsStart),
                      static_cast<unsigned long long>(streamAbsStart + streamBytes - 1));

        RawCurlCtx rawCtx { &pipe };
        NczCurlCtx nczCtx { &nczDec };

        curl_easy_reset(curl);
        curl_easy_setopt(curl, CURLOPT_URL, httpUrl.c_str());
        curl_easy_setopt(curl, CURLOPT_RANGE, rangeBuf);
        if (isNcz) {
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, nczCurlWriteCb);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &nczCtx);
        } else {
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, rawCurlWriteCb);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &rawCtx);
        }
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, pipeCurlProgCb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &pipe);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_SOCKOPTFUNCTION, curlSockOptCb);
        curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 512L * 1024L);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 20L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

        CURLcode res = curl_easy_perform(curl);
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        producerOk = (res == CURLE_OK) && (httpCode == 206 || httpCode == 200);
        if (!producerOk && !cancel.load() && running.load() && !pipe.failed.load()) {
            if (isNcz && !nczDec.error.empty()) {
                outErr = nczDec.error;
            } else {
                outErr = std::string("Wi-Fi transfer error: ") + curl_easy_strerror(res);
            }
        }
    }

    pipe.finishProducer();
    if (writer.joinable()) writer.join();

    if (!producerOk || pipe.failed.load() || !running.load() || cancel.load()) {
        ncmContentStorageDeletePlaceHolder(&cs, &phId);
        if (cancel.load()) {
            outErr = "Cancelled by user";
        } else if (outErr.empty()) {
            if (isNcz && !nczDec.error.empty()) {
                outErr = nczDec.error;
            } else if (R_FAILED(pipe.writeRc)) {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "SD/NAND write failed (0x%08X)", pipe.writeRc);
                outErr = buf;
            } else {
                outErr = "Transfer incomplete or corrupted";
            }
        }
        return false;
    }

    rc = ncmContentStorageRegister(&cs, &contentId, &phId);
    if (R_FAILED(rc)) {
        ncmContentStorageDeletePlaceHolder(&cs, &phId);
        char buf[64];
        std::snprintf(buf, sizeof(buf), "NCM register failed (0x%08X)", rc);
        outErr = buf;
        return false;
    }
    return true;
}

// Mount an installed .cnmt.nca via FS ContentMeta filesystem and read its raw .cnmt payload
bool readCnmtFromInstalledNca(const char* ncaPath, std::vector<u8>& outCnmtBytes) {
    outCnmtBytes.clear();
    FsFileSystem cnmtFs {};
    Result rc = fsOpenFileSystemWithId(&cnmtFs, 0, FsFileSystemType_ContentMeta, ncaPath, FsContentAttributes_All);
    if (R_FAILED(rc)) return false;

    FsDir rootDir {};
    rc = fsFsOpenDirectory(&cnmtFs, "/", FsDirOpenMode_ReadFiles, &rootDir);
    if (R_FAILED(rc)) {
        fsFsClose(&cnmtFs);
        return false;
    }

    std::string cnmtFilePath;
    FsDirectoryEntry dent {};
    s64 totalRead = 0;
    while (R_SUCCEEDED(fsDirRead(&rootDir, &totalRead, 1, &dent)) && totalRead > 0) {
        std::string name(dent.name);
        if (endsWithIgnoreCase(name, ".cnmt")) {
            cnmtFilePath = "/" + name;
            break;
        }
    }
    fsDirClose(&rootDir);

    if (cnmtFilePath.empty()) {
        fsFsClose(&cnmtFs);
        return false;
    }

    FsFile f {};
    rc = fsFsOpenFile(&cnmtFs, cnmtFilePath.c_str(), FsOpenMode_Read, &f);
    if (R_FAILED(rc)) {
        fsFsClose(&cnmtFs);
        return false;
    }

    s64 sz = 0;
    if (R_SUCCEEDED(fsFileGetSize(&f, &sz)) && sz >= static_cast<s64>(sizeof(PackagedContentMetaHeader)) && sz < 4 * 1024 * 1024) {
        outCnmtBytes.resize(static_cast<size_t>(sz));
        u64 bytesRead = 0;
        if (R_FAILED(fsFileRead(&f, 0, outCnmtBytes.data(), static_cast<u64>(sz), FsReadOption_None, &bytesRead)) ||
            bytesRead != static_cast<u64>(sz)) {
            outCnmtBytes.clear();
        }
    }

    fsFileClose(&f);
    fsFsClose(&cnmtFs);
    return !outCnmtBytes.empty();
}

} // namespace

BackgroundInstaller::~BackgroundInstaller() {
    stop();
}

void BackgroundInstaller::updateWakeFlagFile() {
    if (hasActiveOrQueuedJobs()) {
        FILE* f = std::fopen(INSTALL_ACTIVE_FLAG, "wb");
        if (f) {
            std::fputs("1", f);
            std::fclose(f);
        }
    } else {
        std::remove(INSTALL_ACTIVE_FLAG);
    }
}

void BackgroundInstaller::start(int webPort) {
    if (m_running.load()) return;
    mkdir(CONFIG_DIR, 0777);
    mkdir("sdmc:/monolith/tmp", 0777);
    std::remove(INSTALL_ACTIVE_FLAG);

    m_running.store(true);
    m_cancelActive.store(false);
    m_httpThread = std::thread(&BackgroundInstaller::httpServerLoop, this, webPort);
    m_workerThread = std::thread(&BackgroundInstaller::workerLoop, this);
}

void BackgroundInstaller::stop() {
    if (!m_running.load()) return;
    m_cancelActive.store(true);
    m_running.store(false);
    if (m_serverFd >= 0) {
        close(m_serverFd);
        m_serverFd = -1;
    }
    if (m_httpThread.joinable()) m_httpThread.join();
    if (m_workerThread.joinable()) m_workerThread.join();
    std::remove(INSTALL_ACTIVE_FLAG);
}

int BackgroundInstaller::enqueueMissingLanContent(const std::string& pcServerUrl, const LanGameEntry& game, bool installToNand) {
    if (game.missingFiles.empty()) return 0;

    std::string base = pcServerUrl;
    while (!base.empty() && base.back() == '/') base.pop_back();

    int added = 0;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        for (const auto& f : game.missingFiles) {
            InstallJob job;
            job.id = "lan-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(added);
            if (f.kind == "update") job.title = game.title + " (Update)";
            else if (f.kind == "dlc") job.title = game.title + " (DLC)";
            else job.title = game.title;

            job.sourceUrl = base + f.urlPath;
            job.sourceLabel = "Home Network";
            job.stageText = "Queued for direct Wi-Fi install";
            job.totalBytes = f.sizeBytes;
            job.installToNand = installToNand;
            job.status = JobStatus::Queued;
            m_jobs.insert(m_jobs.begin(), std::move(job));
            added++;
        }
    }
    if (added > 0) {
        updateWakeFlagFile();
    }
    return added;
}

void BackgroundInstaller::enqueueLocalFile(const std::string& title, const std::string& localPath, u64 sizeBytes, bool installToNand, bool deleteAfterInstall) {
    InstallJob job;
    job.id = "local-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    job.title = title;
    job.localFile = localPath;
    job.sourceLabel = deleteAfterInstall ? "Web Upload" : "SD Card";
    job.stageText = deleteAfterInstall ? "Queued from browser upload" : "Queued from SD Card";
    job.totalBytes = sizeBytes;
    job.installToNand = installToNand;
    job.deleteAfterInstall = deleteAfterInstall;
    job.status = JobStatus::Queued;

    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_jobs.insert(m_jobs.begin(), std::move(job));
    }
    updateWakeFlagFile();
}

void BackgroundInstaller::cancelActiveJob() {
    m_cancelActive.store(true);
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        for (auto& j : m_jobs) {
            if (j.status == JobStatus::Active) {
                j.stageText = "Cancelling...";
            }
        }
    }
}

void BackgroundInstaller::cancelAllJobs() {
    m_cancelActive.store(true);
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        for (auto& j : m_jobs) {
            if (j.status == JobStatus::Queued) {
                j.status = JobStatus::Failed;
                j.speedMBs = 0.0f;
                j.stageText = "Cancelled";
            } else if (j.status == JobStatus::Active) {
                j.stageText = "Cancelling...";
            }
        }
    }
    updateWakeFlagFile();
}

void BackgroundInstaller::clearFinishedJobs() {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_jobs.erase(
            std::remove_if(m_jobs.begin(), m_jobs.end(), [](const InstallJob& j) {
                return j.status == JobStatus::Done || j.status == JobStatus::Failed;
            }),
            m_jobs.end()
        );
    }
    updateWakeFlagFile();
}

std::vector<InstallJob> BackgroundInstaller::getJobsSnapshot() const {
    std::lock_guard<std::mutex> lk(m_mutex);
    return m_jobs;
}

bool BackgroundInstaller::getActiveJob(InstallJob& out) const {
    std::lock_guard<std::mutex> lk(m_mutex);
    for (const auto& j : m_jobs) {
        if (j.status == JobStatus::Active) {
            out = j;
            return true;
        }
    }
    return false;
}

bool BackgroundInstaller::hasActiveOrQueuedJobs() const {
    if (m_activeUploads.load() > 0) return true;
    std::lock_guard<std::mutex> lk(m_mutex);
    for (const auto& j : m_jobs) {
        if (j.status == JobStatus::Active || j.status == JobStatus::Queued) {
            return true;
        }
    }
    return false;
}

bool BackgroundInstaller::consumeTitlesChangedFlag() {
    return m_titlesChanged.exchange(false);
}

void BackgroundInstaller::updateJobState(const std::string& jobId, float progress, float speedMBs,
                                         const std::string& stage, u64 doneBytes, u64 totalBytes) {
    std::lock_guard<std::mutex> lk(m_mutex);
    for (auto& j : m_jobs) {
        if (j.id == jobId) {
            if (progress >= 0.0f) j.progress = std::clamp(progress, 0.0f, 100.0f);
            if (speedMBs >= 0.0f) j.speedMBs = speedMBs;
            if (!stage.empty())   j.stageText = stage;
            if (doneBytes > 0)    j.doneBytes = doneBytes;
            if (totalBytes > 0)   j.totalBytes = totalBytes;
            break;
        }
    }
}

void BackgroundInstaller::httpServerLoop(int port) {
    m_serverFd = socket(AF_INET, SOCK_STREAM, 0);
    if (m_serverFd < 0) return;

    int opt = 1;
    setsockopt(m_serverFd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(static_cast<uint16_t>(port));

    if (bind(m_serverFd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        close(m_serverFd);
        m_serverFd = -1;
        return;
    }
    listen(m_serverFd, 4);

    while (m_running.load()) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(m_serverFd, &rfds);
        struct timeval tv { 0, 200000 };
        int sel = select(m_serverFd + 1, &rfds, nullptr, nullptr, &tv);
        if (sel <= 0) continue;

        struct sockaddr_in cli {};
        socklen_t clilen = sizeof(cli);
        int cfd = accept(m_serverFd, reinterpret_cast<struct sockaddr*>(&cli), &clilen);
        if (cfd >= 0) {
            handleHttpClient(cfd);
            close(cfd);
        }
    }
}

void BackgroundInstaller::handleHttpClient(int cfd) {
    std::string req;
    char buf[8192];
    size_t headerEnd = std::string::npos;

    while (headerEnd == std::string::npos && req.size() < 32768) {
        ssize_t n = recv(cfd, buf, sizeof(buf), 0);
        if (n <= 0) return;
        req.append(buf, static_cast<size_t>(n));
        headerEnd = req.find("\r\n\r\n");
    }
    if (headerEnd == std::string::npos) return;

    std::string headers = req.substr(0, headerEnd);
    std::string firstLine = headers.substr(0, headers.find("\r\n"));

    auto sendResp = [&](const char* status, const char* ctype, const std::string& body) {
        std::ostringstream oss;
        oss << "HTTP/1.1 " << status << "\r\n"
            << "Content-Type: " << ctype << "\r\n"
            << "Content-Length: " << body.size() << "\r\n"
            << "Connection: close\r\n\r\n"
            << body;
        std::string s = oss.str();
        send(cfd, s.data(), s.size(), 0);
    };

    if (firstLine.rfind("GET / ", 0) == 0 || firstLine.rfind("GET /index.html", 0) == 0) {
        sendResp("200 OK", "text/html; charset=utf-8", EMBEDDED_WEB_UPLOADER_HTML);
        return;
    }

    if (firstLine.rfind("GET /api/status", 0) == 0) {
        auto snap = getJobsSnapshot();
        std::ostringstream js;
        js << "{\"ok\":true,\"jobs\":[";
        for (size_t i = 0; i < snap.size(); ++i) {
            if (i) js << ",";
            js << "{\"title\":\"" << snap[i].title << "\",\"stage\":\"" << snap[i].stageText
               << "\",\"progress\":" << snap[i].progress << ",\"speed\":" << snap[i].speedMBs << "}";
        }
        js << "]}";
        sendResp("200 OK", "application/json", js.str());
        return;
    }

    if (firstLine.rfind("POST /upload", 0) == 0) {
        u64 contentLen = 0;
        std::string lowerHdr = headers;
        std::transform(lowerHdr.begin(), lowerHdr.end(), lowerHdr.begin(), ::tolower);
        size_t clPos = lowerHdr.find("content-length:");
        if (clPos != std::string::npos) {
            contentLen = std::strtoull(headers.c_str() + clPos + 15, nullptr, 10);
        }

        std::string filename = "uploaded_game.nsp";
        size_t nPos = firstLine.find("name=");
        if (nPos != std::string::npos) {
            size_t sp = firstLine.find(' ', nPos);
            filename = firstLine.substr(nPos + 5, (sp == std::string::npos) ? std::string::npos : sp - (nPos + 5));
        }
        std::string ext = ".nsp";
        if (endsWithIgnoreCase(filename, ".nsz")) ext = ".nsz";
        else if (endsWithIgnoreCase(filename, ".xci")) ext = ".xci";
        else if (endsWithIgnoreCase(filename, ".xcz")) ext = ".xcz";

        std::string cleanTitle = filename;
        size_t dot = cleanTitle.find_last_of('.');
        if (dot != std::string::npos) cleanTitle = cleanTitle.substr(0, dot);

        std::string tmpPath = "sdmc:/monolith/tmp/web_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ext;
        FILE* f = std::fopen(tmpPath.c_str(), "wb");
        if (!f) {
            sendResp("500 Internal Server Error", "text/plain", "SD write failed");
            return;
        }

        m_activeUploads.fetch_add(1);
        updateWakeFlagFile();

        std::string leftover = req.substr(headerEnd + 4);
        u64 written = 0;
        if (!leftover.empty()) {
            std::fwrite(leftover.data(), 1, leftover.size(), f);
            written += leftover.size();
        }
        while (written < contentLen && m_running.load()) {
            ssize_t n = recv(cfd, buf, sizeof(buf), 0);
            if (n <= 0) break;
            std::fwrite(buf, 1, static_cast<size_t>(n), f);
            written += static_cast<u64>(n);
        }
        std::fclose(f);

        enqueueLocalFile(cleanTitle, tmpPath, written, false);
        m_activeUploads.fetch_sub(1);
        updateWakeFlagFile();
        sendResp("200 OK", "application/json", "{\"ok\":true}");
        return;
    }

    sendResp("404 Not Found", "text/plain", "Not found");
}

bool BackgroundInstaller::installNsp(InstallJob& job, const std::string& httpUrl,
                                     const std::string& localPath, std::string& outErr) {
    InstallSpeedBoost speedBoost; // Boosts WLAN priority & CPU to 1.785 GHz for max Wi-Fi + Zstd + NCM speed!

    FILE* localFile = nullptr;
    CURL* curl = nullptr;
    if (!localPath.empty()) {
        localFile = std::fopen(localPath.c_str(), "rb");
        if (!localFile) {
            outErr = "Failed to open uploaded file";
            return false;
        }
    } else {
        curl = curl_easy_init();
        if (!curl) {
            outErr = "Network init failed";
            return false;
        }
    }

    auto cleanupHandles = [&]() {
        if (curl) { curl_easy_cleanup(curl); curl = nullptr; }
        if (localFile) { std::fclose(localFile); localFile = nullptr; }
    };

    updateJobState(job.id, 1.0f, 0.0f, "Reading package header over Wi-Fi...");

    // 1. Parse PFS0 (.nsp/.nsz) or HFS0 (.xci/.xcz) directly over HTTP Range (ZERO SD temp file!)
    std::vector<ContainerEntry> entries;
    if (!parseContainerEntries(curl, httpUrl, localFile, entries, m_running, m_cancelActive, outErr)) {
        cleanupHandles();
        return false;
    }

    u64 totalNetPayloadBytes = 0;
    for (const auto& e : entries) {
        if (endsWithIgnoreCase(e.name, ".nca") || endsWithIgnoreCase(e.name, ".ncz")) {
            totalNetPayloadBytes += e.size;
        }
    }

    auto findContentEntry = [&](const std::string& hex32, bool& outIsNcz) -> const ContainerEntry* {
        std::string ncaName = hex32 + ".nca";
        std::string nczName = hex32 + ".ncz";
        for (const auto& e : entries) {
            if (e.name == ncaName) { outIsNcz = false; return &e; }
            if (e.name == nczName) { outIsNcz = true;  return &e; }
        }
        return nullptr;
    };

    // 2. Open target NcmContentStorage
    NcmStorageId storageId = job.installToNand ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard;
    NcmContentStorage cs {};
    Result rc = ncmOpenContentStorage(&cs, storageId);
    if (R_FAILED(rc)) {
        cleanupHandles();
        outErr = "Failed to open Switch content storage";
        return false;
    }

    // 3. Import ticket (.tik) and certificate (.cert) via ES if present
    updateJobState(job.id, 2.0f, 0.0f, "Importing ticket & preparing metadata...");
    std::vector<u8> tikBuf, certBuf;
    for (const auto& e : entries) {
        if (endsWithIgnoreCase(e.name, ".tik") && e.size > 0 && e.size < 256 * 1024) {
            fetchSmallRange(curl, httpUrl, localFile, e.absOffset, e.size, tikBuf, m_running, m_cancelActive);
        } else if (endsWithIgnoreCase(e.name, ".cert") && e.size > 0 && e.size < 256 * 1024) {
            fetchSmallRange(curl, httpUrl, localFile, e.absOffset, e.size, certBuf, m_running, m_cancelActive);
        }
    }
    if (!tikBuf.empty() && !certBuf.empty()) {
        esImportTicketRaw(tikBuf.data(), tikBuf.size(), certBuf.data(), certBuf.size());
    }

    // 4. Find all .cnmt.nca (or .cnmt.ncz) entries
    std::vector<const ContainerEntry*> cnmtEntries;
    for (const auto& e : entries) {
        if (endsWithIgnoreCase(e.name, ".cnmt.nca") || endsWithIgnoreCase(e.name, ".cnmt.ncz")) {
            cnmtEntries.push_back(&e);
        }
    }
    if (cnmtEntries.empty()) {
        ncmContentStorageClose(&cs);
        cleanupHandles();
        outErr = "No .cnmt metadata found in package";
        return false;
    }

    u64 globalNetBytes = 0;
    auto progressCb = [&](u64 netBytes, float speedMBs) {
        float pct = (totalNetPayloadBytes > 0)
            ? std::min(97.0f, 3.0f + 94.0f * (static_cast<float>(netBytes) / static_cast<float>(totalNetPayloadBytes)))
            : 50.0f;
        char stBuf[96];
        if (speedMBs > 0.05f) {
            std::snprintf(stBuf, sizeof(stBuf), "Streaming direct  •  %.1f MB/s", speedMBs);
        } else {
            std::snprintf(stBuf, sizeof(stBuf), "Streaming directly to storage...");
        }
        updateJobState(job.id, pct, speedMBs, stBuf, netBytes, totalNetPayloadBytes);
    };

    NcmContentMetaDatabase metaDb {};
    rc = ncmOpenContentMetaDatabase(&metaDb, storageId);
    if (R_FAILED(rc)) {
        ncmContentStorageClose(&cs);
        cleanupHandles();
        outErr = "Failed to open NCM metadata database";
        return false;
    }

    bool allOk = true;
    for (const ContainerEntry* cnmtEntry : cnmtEntries) {
        if (!m_running.load() || m_cancelActive.load()) { allOk = false; outErr = "Cancelled by user"; break; }

        NcmContentId cnmtId {};
        if (!hexToContentId(cnmtEntry->name.substr(0, 32), cnmtId)) {
            allOk = false;
            outErr = "Malformed .cnmt filename";
            break;
        }
        bool cnmtIsNcz = endsWithIgnoreCase(cnmtEntry->name, ".ncz");

        if (!streamContentToStorage(curl, httpUrl, localFile, *cnmtEntry, cnmtIsNcz, cs, cnmtId,
                                    globalNetBytes, m_running, m_cancelActive, progressCb, outErr)) {
            allOk = false;
            break;
        }

        char cnmtPath[FS_MAX_PATH] {};
        if (R_FAILED(ncmContentStorageGetPath(&cs, cnmtPath, sizeof(cnmtPath), &cnmtId))) {
            allOk = false;
            outErr = "Failed to resolve installed CNMT path";
            break;
        }

        s64 cnmtInstalledSize = static_cast<s64>(cnmtEntry->size);
        ncmContentStorageGetSizeFromContentId(&cs, &cnmtInstalledSize, &cnmtId);

        std::vector<u8> cnmtBytes;
        if (!readCnmtFromInstalledNca(cnmtPath, cnmtBytes)) {
            allOk = false;
            outErr = "Failed to read .cnmt metadata (check sigpatches/keys)";
            break;
        }

        PackagedContentMetaHeader pmh {};
        std::memcpy(&pmh, cnmtBytes.data(), sizeof(pmh));

        const size_t extHdrOff = sizeof(PackagedContentMetaHeader);
        const size_t infosOff  = extHdrOff + pmh.extended_header_size;
        if (infosOff + static_cast<size_t>(pmh.content_count) * sizeof(NcmPackagedContentInfo) > cnmtBytes.size()) {
            allOk = false;
            outErr = "Truncated .cnmt content table";
            break;
        }

        const auto* pkgInfos = reinterpret_cast<const NcmPackagedContentInfo*>(cnmtBytes.data() + infosOff);
        std::vector<NcmContentInfo> contentInfos;
        contentInfos.reserve(pmh.content_count);
        for (u16 c = 0; c < pmh.content_count; ++c) {
            if (pkgInfos[c].info.content_type <= NcmContentType_LegalInformation) {
                contentInfos.push_back(pkgInfos[c].info);
            }
        }

        // Stream & register every required .nca / .ncz content file directly over HTTP Range!
        for (const auto& cinfo : contentInfos) {
            if (!m_running.load() || m_cancelActive.load()) { allOk = false; outErr = "Cancelled by user"; break; }
            std::string hex32 = contentIdToHex(cinfo.content_id);
            bool isNcz = false;
            const ContainerEntry* ncaEntry = findContentEntry(hex32, isNcz);
            if (!ncaEntry) {
                bool hasIt = false;
                if (R_SUCCEEDED(ncmContentStorageHas(&cs, &hasIt, &cinfo.content_id)) && hasIt) continue;
                allOk = false;
                outErr = "Missing content NCA: " + hex32.substr(0, 12) + "...";
                break;
            }
            if (!streamContentToStorage(curl, httpUrl, localFile, *ncaEntry, isNcz, cs, cinfo.content_id,
                                        globalNetBytes, m_running, m_cancelActive, progressCb, outErr)) {
                allOk = false;
                break;
            }
        }
        if (!allOk) break;

        // Build Horizon OS NcmContentMetaHeader + extended header + cnmt + content records
        updateJobState(job.id, 98.0f, 0.0f, "Registering title with Horizon OS...");

        NcmContentInfo cnmtInfo {};
        cnmtInfo.content_id = cnmtId;
        ncmU64ToContentInfoSize(static_cast<u64>(cnmtInstalledSize) & 0xFFFFFFFFFFFFULL, &cnmtInfo);
        cnmtInfo.content_type = NcmContentType_Meta;

        NcmContentMetaHeader installHdr {};
        installHdr.extended_header_size = pmh.extended_header_size;
        installHdr.content_count = static_cast<u16>(contentInfos.size() + 1);
        installHdr.content_meta_count = pmh.content_meta_count;
        installHdr.attributes = pmh.attributes;
        installHdr.storage_id = 0;

        std::vector<u8> metaBuf;
        auto appendRaw = [&](const void* src, size_t sz) {
            const auto* b = static_cast<const u8*>(src);
            metaBuf.insert(metaBuf.end(), b, b + sz);
        };
        appendRaw(&installHdr, sizeof(installHdr));
        if (pmh.extended_header_size > 0) {
            appendRaw(cnmtBytes.data() + extHdrOff, pmh.extended_header_size);
        }
        appendRaw(&cnmtInfo, sizeof(cnmtInfo));
        for (const auto& ci : contentInfos) {
            appendRaw(&ci, sizeof(ci));
        }
        if (pmh.type == NcmContentMetaType_Patch && pmh.extended_header_size >= sizeof(NcmPatchMetaExtendedHeader)) {
            NcmPatchMetaExtendedHeader patchExt {};
            std::memcpy(&patchExt, cnmtBytes.data() + extHdrOff, sizeof(patchExt));
            if (patchExt.extended_data_size > 0 && patchExt.extended_data_size < 4 * 1024 * 1024) {
                metaBuf.resize(metaBuf.size() + patchExt.extended_data_size, 0);
            }
        }

        NcmContentMetaKey metaKey {};
        metaKey.id = pmh.title_id;
        metaKey.version = pmh.version;
        metaKey.type = pmh.type;
        metaKey.install_type = NcmContentInstallType_Full;

        rc = ncmContentMetaDatabaseSet(&metaDb, &metaKey, metaBuf.data(), metaBuf.size());
        if (R_SUCCEEDED(rc)) rc = ncmContentMetaDatabaseCommit(&metaDb);
        if (R_FAILED(rc)) {
            allOk = false;
            char buf[64];
            std::snprintf(buf, sizeof(buf), "NCM metadata commit failed (0x%08X)", rc);
            outErr = buf;
            break;
        }

        u64 baseTid = getBaseTitleId(pmh.title_id, pmh.type);
        rc = nsPushMergedApplicationRecord(baseTid, metaKey, storageId);
        if (R_FAILED(rc)) {
            allOk = false;
            char buf[64];
            std::snprintf(buf, sizeof(buf), "NS record registration failed (0x%08X)", rc);
            outErr = buf;
            break;
        }
    }

    ncmContentMetaDatabaseClose(&metaDb);
    ncmContentStorageClose(&cs);
    cleanupHandles();
    return allOk;
}

void BackgroundInstaller::workerLoop() {
    while (m_running.load()) {
        if (m_paused.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }

        InstallJob current;
        bool hasJob = false;
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            for (auto it = m_jobs.rbegin(); it != m_jobs.rend(); ++it) {
                if (it->status == JobStatus::Queued) {
                    it->status = JobStatus::Active;
                    it->stageText = "Connecting to PC server...";
                    current = *it;
                    hasJob = true;
                    break;
                }
            }
        }

        if (!hasJob) {
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
            continue;
        }

        m_cancelActive.store(false);
        updateWakeFlagFile();

        std::string pcBaseUrl = extractPcBaseUrl(current.sourceUrl);
        std::atomic<bool> jobFinished{false};
        std::thread statusReporter;
        if (!pcBaseUrl.empty()) {
            std::string jobIdCopy = current.id;
            InstallJob initialSnap = current;
            statusReporter = std::thread([this, pcBaseUrl, jobIdCopy, initialSnap, &jobFinished]() {
                postInstallStatus(pcBaseUrl, initialSnap, "start");
                while (!jobFinished.load() && m_running.load()) {
                    for (int i = 0; i < 10 && !jobFinished.load() && m_running.load(); ++i) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    }
                    if (jobFinished.load() || !m_running.load()) break;
                    InstallJob snap {};
                    bool found = false;
                    {
                        std::lock_guard<std::mutex> lk(m_mutex);
                        for (const auto& j : m_jobs) {
                            if (j.id == jobIdCopy) { snap = j; found = true; break; }
                        }
                    }
                    if (found) {
                        postInstallStatus(pcBaseUrl, snap, "progress");
                    }
                }
            });
        }

        std::string errMsg;
        bool ok = installNsp(current, current.sourceUrl, current.localFile, errMsg);

        if (current.deleteAfterInstall && !current.localFile.empty()) {
            std::remove(current.localFile.c_str());
        }

        bool wasCancelled = m_cancelActive.load();
        m_cancelActive.store(false);

        InstallJob finalSnap = current;
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            for (auto& j : m_jobs) {
                if (j.id == current.id) {
                    j.status = ok ? JobStatus::Done : JobStatus::Failed;
                    j.progress = ok ? 100.0f : j.progress;
                    j.speedMBs = 0.0f;
                    if (ok) {
                        j.stageText = "Installed — ready to play!";
                        if (j.totalBytes > 0) j.doneBytes = j.totalBytes;
                    } else if (wasCancelled) {
                        j.stageText = "Cancelled";
                    } else {
                        j.stageText = errMsg.empty() ? "Install failed" : errMsg;
                    }
                    finalSnap = j;
                    break;
                }
            }
        }

        if (statusReporter.joinable()) {
            jobFinished.store(true);
            statusReporter.join();
        }
        if (!pcBaseUrl.empty()) {
            const char* finalEvent = ok ? "done" : (wasCancelled ? "cancelled" : "failed");
            postInstallStatus(pcBaseUrl, finalSnap, finalEvent, ok ? "" : (wasCancelled ? "Cancelled by user" : errMsg));
        }

        if (ok) {
            m_titlesChanged.store(true);
        }
        updateWakeFlagFile();
    }
}

} // namespace monolith
