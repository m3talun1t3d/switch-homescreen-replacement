#include "installer.hpp"
#include "config.hpp"

#include <arpa/inet.h>
#include <curl/curl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace monolith {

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
<div style="color:rgba(248,250,252,.7);font-size:13.5px">Drop any .nsp game file below. Your Switch installs it silently in the background.</div></div>
<div class="card"><div class="drop" onclick="document.getElementById('f').click()" ondragover="event.preventDefault()" ondrop="event.preventDefault();sendFiles(event.dataTransfer.files)">
<div style="font-size:30px;margin-bottom:6px">⬆</div><div style="font-size:16px;font-weight:900">Drop Game Files Here</div>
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

// PFS0 binary structures for native NSP installation via libnx ncm/ns/es
struct Pfs0Header {
    u32 magic;       // "PFS0"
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

// Minimal ES ticket import wrapper (service "es", cmd 1 = ImportTicket)
static Result esImportTicketRaw(const void* tikBuf, size_t tikSize, const void* certBuf, size_t certSize) {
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

static bool hexToContentId(const std::string& hex32, NcmContentId& out) {
    if (hex32.size() < 32) return false;
    for (int i = 0; i < 16; ++i) {
        unsigned int byteVal = 0;
        if (std::sscanf(hex32.c_str() + i * 2, "%2x", &byteVal) != 1) return false;
        out.c[i] = static_cast<u8>(byteVal);
    }
    return true;
}

BackgroundInstaller::~BackgroundInstaller() {
    stop();
}

void BackgroundInstaller::start(int webPort) {
    if (m_running.load()) return;
    mkdir(CONFIG_DIR, 0777);
    mkdir("sdmc:/monolith/tmp", 0777);

    m_running.store(true);
    m_httpThread = std::thread(&BackgroundInstaller::httpServerLoop, this, webPort);
    m_workerThread = std::thread(&BackgroundInstaller::workerLoop, this);
}

void BackgroundInstaller::stop() {
    if (!m_running.load()) return;
    m_running.store(false);
    if (m_serverFd >= 0) {
        close(m_serverFd);
        m_serverFd = -1;
    }
    if (m_httpThread.joinable()) m_httpThread.join();
    if (m_workerThread.joinable()) m_workerThread.join();
}

int BackgroundInstaller::enqueueMissingLanContent(const std::string& pcServerUrl, const LanGameEntry& game, bool installToNand) {
    if (game.missingFiles.empty()) return 0;

    std::string base = pcServerUrl;
    while (!base.empty() && base.back() == '/') base.pop_back();

    std::lock_guard<std::mutex> lk(m_mutex);
    int added = 0;
    for (const auto& f : game.missingFiles) {
        InstallJob job;
        job.id = "lan-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" + std::to_string(added);
        if (f.kind == "update") job.title = game.title + " (Update)";
        else if (f.kind == "dlc") job.title = game.title + " (DLC)";
        else job.title = game.title;

        job.sourceUrl = base + f.urlPath;
        job.sourceLabel = "Home Network";
        job.stageText = "Queued for Wi-Fi install";
        job.totalBytes = f.sizeBytes;
        job.installToNand = installToNand;
        job.status = JobStatus::Queued;
        m_jobs.insert(m_jobs.begin(), std::move(job));
        added++;
    }
    return added;
}

void BackgroundInstaller::enqueueLocalFile(const std::string& title, const std::string& localPath, u64 sizeBytes, bool installToNand) {
    InstallJob job;
    job.id = "web-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    job.title = title;
    job.localFile = localPath;
    job.sourceLabel = "Web Upload";
    job.stageText = "Queued from browser upload";
    job.totalBytes = sizeBytes;
    job.installToNand = installToNand;
    job.status = JobStatus::Queued;

    std::lock_guard<std::mutex> lk(m_mutex);
    m_jobs.insert(m_jobs.begin(), std::move(job));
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

bool BackgroundInstaller::consumeTitlesChangedFlag() {
    return m_titlesChanged.exchange(false);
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

    if (listen(m_serverFd, 4) < 0) {
        close(m_serverFd);
        m_serverFd = -1;
        return;
    }

    while (m_running.load()) {
        struct timeval tv { 0, 40000 };
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(m_serverFd, &rfds);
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
    char buf[4096];
    size_t headerEnd = std::string::npos;

    while (headerEnd == std::string::npos && req.size() < 16384) {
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
            << "Access-Control-Allow-Origin: *\r\n"
            << "Connection: close\r\n\r\n"
            << body;
        std::string full = oss.str();
        send(cfd, full.data(), full.size(), 0);
    };

    if (firstLine.rfind("GET /api/status", 0) == 0) {
        std::ostringstream js;
        js << "{\"jobs\":[";
        auto snap = getJobsSnapshot();
        for (size_t i = 0; i < snap.size(); ++i) {
            if (i > 0) js << ",";
            js << "{\"title\":\"" << snap[i].title << "\",\"stage\":\"" << snap[i].stageText
               << "\",\"progress\":" << snap[i].progress << "}";
        }
        js << "]}";
        sendResp("200 OK", "application/json", js.str());
        return;
    }

    if (firstLine.rfind("GET /", 0) == 0) {
        sendResp("200 OK", "text/html; charset=utf-8", EMBEDDED_WEB_UPLOADER_HTML);
        return;
    }

    if (firstLine.rfind("POST /upload", 0) == 0) {
        // Parse Content-Length
        u64 contentLen = 0;
        size_t clPos = headers.find("Content-Length:");
        if (clPos == std::string::npos) clPos = headers.find("content-length:");
        if (clPos != std::string::npos) {
            contentLen = std::strtoull(headers.c_str() + clPos + 15, nullptr, 10);
        }

        // Parse optional ?name=
        std::string filename = "uploaded_game.nsp";
        size_t nPos = firstLine.find("name=");
        if (nPos != std::string::npos) {
            size_t sp = firstLine.find(' ', nPos);
            filename = firstLine.substr(nPos + 5, (sp == std::string::npos) ? std::string::npos : sp - (nPos + 5));
        }
        std::string cleanTitle = filename;
        size_t dot = cleanTitle.find_last_of('.');
        if (dot != std::string::npos) cleanTitle = cleanTitle.substr(0, dot);

        std::string tmpPath = "sdmc:/monolith/tmp/web_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".nsp";
        FILE* f = std::fopen(tmpPath.c_str(), "wb");
        if (!f) {
            sendResp("500 Internal Server Error", "text/plain", "SD write failed");
            return;
        }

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
        sendResp("200 OK", "application/json", "{\"ok\":true}");
        return;
    }

    sendResp("404 Not Found", "text/plain", "Not found");
}

struct DownloadCtx {
    FILE* file = nullptr;
    BackgroundInstaller* self = nullptr;
    std::string jobId;
    u64 written = 0;
    u64 total = 0;
    std::chrono::steady_clock::time_point lastTick;
    u64 lastBytes = 0;
};

static size_t curlWriteFileCb(void* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* ctx = static_cast<DownloadCtx*>(userdata);
    size_t bytes = size * nmemb;
    size_t w = std::fwrite(ptr, 1, bytes, ctx->file);
    ctx->written += w;
    return w;
}

bool BackgroundInstaller::downloadToTemp(InstallJob& job, const std::string& tempPath) {
    FILE* f = std::fopen(tempPath.c_str(), "wb");
    if (!f) return false;

    DownloadCtx ctx;
    ctx.file = f;
    ctx.self = this;
    ctx.jobId = job.id;
    ctx.total = job.totalBytes;
    ctx.lastTick = std::chrono::steady_clock::now();

    CURL* curl = curl_easy_init();
    if (!curl) {
        std::fclose(f);
        return false;
    }

    curl_easy_setopt(curl, CURLOPT_URL, job.sourceUrl.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteFileCb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);

    auto progCb = [](void* clientp, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) -> int {
        auto* c = static_cast<DownloadCtx*>(clientp);
        auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - c->lastTick).count();
        if (dt >= 0.4) {
            double speed = (static_cast<double>(dlnow - c->lastBytes) / (1024.0 * 1024.0)) / dt;
            u64 tot = (dltotal > 0) ? static_cast<u64>(dltotal) : c->total;
            float pct = (tot > 0) ? static_cast<float>(dlnow * 70.0 / static_cast<double>(tot)) : 10.0f;
            {
                std::lock_guard<std::mutex> lk(c->self->m_mutex);
                for (auto& j : c->self->m_jobs) {
                    if (j.id == c->jobId) {
                        j.doneBytes = static_cast<u64>(dlnow);
                        j.totalBytes = tot;
                        j.progress = std::min(70.0f, pct);
                        j.speedMBs = static_cast<float>(speed);
                        j.stageText = "Downloading over Wi-Fi...";
                        break;
                    }
                }
            }
            c->lastTick = now;
            c->lastBytes = static_cast<u64>(dlnow);
        }
        return c->self->m_running.load() ? 0 : 1;
    };

    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, static_cast<int(*)(void*, curl_off_t, curl_off_t, curl_off_t, curl_off_t)>(progCb));
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);

    CURLcode res = curl_easy_perform(curl);
    curl_easy_cleanup(curl);
    std::fclose(f);
    return (res == CURLE_OK);
}

bool BackgroundInstaller::installNspFile(InstallJob& job, const std::string& nspPath) {
    FILE* f = std::fopen(nspPath.c_str(), "rb");
    if (!f) return false;

    Pfs0Header hdr {};
    if (std::fread(&hdr, sizeof(hdr), 1, f) != 1 || hdr.magic != 0x30534650 /* PFS0 */ || hdr.fileCount == 0 || hdr.fileCount > 512) {
        std::fclose(f);
        return false;
    }

    std::vector<Pfs0FileEntry> entries(hdr.fileCount);
    if (std::fread(entries.data(), sizeof(Pfs0FileEntry), hdr.fileCount, f) != hdr.fileCount) {
        std::fclose(f);
        return false;
    }

    std::string strTable(hdr.strTableSize, '\0');
    if (std::fread(strTable.data(), 1, hdr.strTableSize, f) != hdr.strTableSize) {
        std::fclose(f);
        return false;
    }

    u64 dataBase = sizeof(Pfs0Header) + hdr.fileCount * sizeof(Pfs0FileEntry) + hdr.strTableSize;
    NcmStorageId storageId = job.installToNand ? NcmStorageId_BuiltInUser : NcmStorageId_SdCard;

    NcmContentStorage contentStorage {};
    if (R_FAILED(ncmOpenContentStorage(&contentStorage, storageId))) {
        std::fclose(f);
        return false;
    }

    // 1. Collect ticket (.tik) and certificate (.cert) if present and import via ES
    std::vector<u8> tikBuf, certBuf;
    for (u32 i = 0; i < hdr.fileCount; ++i) {
        const char* name = strTable.c_str() + entries[i].strOffset;
        std::string fname(name);
        if (fname.size() > 4 && fname.substr(fname.size() - 4) == ".tik") {
            tikBuf.resize(entries[i].dataSize);
            std::fseek(f, static_cast<long>(dataBase + entries[i].dataOffset), SEEK_SET);
            std::fread(tikBuf.data(), 1, entries[i].dataSize, f);
        } else if (fname.size() > 5 && fname.substr(fname.size() - 5) == ".cert") {
            certBuf.resize(entries[i].dataSize);
            std::fseek(f, static_cast<long>(dataBase + entries[i].dataOffset), SEEK_SET);
            std::fread(certBuf.data(), 1, entries[i].dataSize, f);
        }
    }
    if (!tikBuf.empty() && !certBuf.empty()) {
        esImportTicketRaw(tikBuf.data(), tikBuf.size(), certBuf.data(), certBuf.size());
    }

    // 2. Write every .nca file into NcmContentStorage placeholders and register them
    std::vector<u8> copyBuf(1024 * 1024); // 1 MB streaming buffer
    bool allOk = true;
    u32 ncaDone = 0;

    for (u32 i = 0; i < hdr.fileCount && m_running.load(); ++i) {
        std::string fname(strTable.c_str() + entries[i].strOffset);
        if (fname.size() < 36 || fname.substr(fname.size() - 4) != ".nca") continue;

        NcmContentId contentId {};
        if (!hexToContentId(fname.substr(0, 32), contentId)) continue;

        bool hasContent = false;
        ncmContentStorageHas(&contentStorage, &hasContent, &contentId);
        if (hasContent) {
            ncaDone++;
            continue;
        }

        NcmPlaceHolderId phId {};
        if (R_FAILED(ncmContentStorageGeneratePlaceHolderId(&contentStorage, &phId))) {
            allOk = false;
            break;
        }
        ncmContentStorageDeletePlaceHolder(&contentStorage, &phId);
        if (R_FAILED(ncmContentStorageCreatePlaceHolder(&contentStorage, &contentId, &phId, entries[i].dataSize))) {
            allOk = false;
            break;
        }

        std::fseek(f, static_cast<long>(dataBase + entries[i].dataOffset), SEEK_SET);
        u64 offset = 0;
        u64 rem = entries[i].dataSize;
        while (rem > 0 && m_running.load()) {
            size_t chunk = static_cast<size_t>(std::min<u64>(copyBuf.size(), rem));
            if (std::fread(copyBuf.data(), 1, chunk, f) != chunk) {
                allOk = false;
                break;
            }
            if (R_FAILED(ncmContentStorageWritePlaceHolder(&contentStorage, &phId, offset, copyBuf.data(), chunk))) {
                allOk = false;
                break;
            }
            offset += chunk;
            rem -= chunk;

            float ncaPct = 70.0f + 28.0f * (static_cast<float>(ncaDone) + static_cast<float>(offset) / static_cast<float>(entries[i].dataSize)) / std::max<u32>(1, hdr.fileCount);
            std::lock_guard<std::mutex> lk(m_mutex);
            for (auto& j : m_jobs) {
                if (j.id == job.id) {
                    j.progress = std::min(98.0f, ncaPct);
                    j.stageText = "Installing game data...";
                    break;
                }
            }
        }

        if (!allOk) {
            ncmContentStorageDeletePlaceHolder(&contentStorage, &phId);
            break;
        }

        if (R_FAILED(ncmContentStorageRegister(&contentStorage, &contentId, &phId))) {
            ncmContentStorageDeletePlaceHolder(&contentStorage, &phId);
            allOk = false;
            break;
        }
        ncaDone++;
    }

    ncmContentStorageClose(&contentStorage);
    std::fclose(f);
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
                    it->stageText = "Starting transfer...";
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

        std::string nspFile = current.localFile;
        bool downloadedTemp = false;
        bool ok = true;

        if (nspFile.empty() && !current.sourceUrl.empty()) {
            nspFile = "sdmc:/monolith/tmp/" + current.id + ".nsp";
            downloadedTemp = true;
            ok = downloadToTemp(current, nspFile);
        }

        if (ok) {
            ok = installNspFile(current, nspFile);
        }

        if (downloadedTemp || !current.localFile.empty()) {
            std::remove(nspFile.c_str());
        }

        {
            std::lock_guard<std::mutex> lk(m_mutex);
            for (auto& j : m_jobs) {
                if (j.id == current.id) {
                    j.status = ok ? JobStatus::Done : JobStatus::Failed;
                    j.progress = ok ? 100.0f : j.progress;
                    j.speedMBs = 0.0f;
                    j.stageText = ok ? "Ready to play" : "Install failed (check Wi-Fi or storage)";
                    break;
                }
            }
        }

        if (ok) {
            m_titlesChanged.store(true);
        }
    }
}

} // namespace monolith
