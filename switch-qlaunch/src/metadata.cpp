#include "metadata.hpp"
#include "config.hpp"

#include <curl/curl.h>
#include <sys/stat.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

namespace monolith {

namespace {

bool fileExistsNonEmpty(const std::string& path, size_t minBytes = 1024) {
    struct stat st {};
    return (stat(path.c_str(), &st) == 0 && static_cast<size_t>(st.st_size) >= minBytes);
}

std::string urlEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

std::string jsonEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n' || c == '\r' || c == '\t') out += " ";
        else if (c >= 0x20) out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string jsonUnescapeStr(const std::string& obj, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    size_t pos = obj.find(needle);
    if (pos == std::string::npos) return "";
    pos = obj.find(':', pos + needle.size());
    if (pos == std::string::npos) return "";
    while (pos + 1 < obj.size() && (obj[pos + 1] == ' ' || obj[pos + 1] == '\t' || obj[pos + 1] == '\n' || obj[pos + 1] == '\r')) pos++;
    if (pos + 1 >= obj.size() || obj[pos + 1] != '"') return "";
    size_t i = pos + 2;
    std::string out;
    while (i < obj.size()) {
        char c = obj[i++];
        if (c == '"') break;
        if (c == '\\' && i < obj.size()) {
            char esc = obj[i++];
            if (esc == 'n' || esc == 'r' || esc == 't') out.push_back(' ');
            else if (esc == '"' || esc == '\\' || esc == '/') out.push_back(esc);
            else if (esc == 'u' && i + 4 <= obj.size()) {
                unsigned int cp = 0;
                std::sscanf(obj.substr(i, 4).c_str(), "%4x", &cp);
                i += 4;
                if (cp == 0x2018 || cp == 0x2019) out.push_back('\'');
                else if (cp == 0x201C || cp == 0x201D) out.push_back('"');
                else if (cp == 0x2013 || cp == 0x2014) out += "-";
                else if (cp == 0x2026) out += "...";
                else if (cp == 0x2022) out += "\xE2\x80\xA2";
                else if (cp == 0x2122 || cp == 0x00AE) { /* strip TM / R */ }
                else if (cp >= 0x20 && cp < 0x7F) out.push_back(static_cast<char>(cp));
                else if (cp >= 0x80 && cp <= 0x7FF) {
                    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                } else if (cp >= 0x800) {
                    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
                    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                }
            }
        } else {
            out.push_back(c);
        }
    }
    return out;
}

int jsonIntField(const std::string& obj, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    size_t pos = obj.find(needle);
    if (pos == std::string::npos) return 0;
    pos = obj.find(':', pos + needle.size());
    if (pos == std::string::npos) return 0;
    return std::atoi(obj.c_str() + pos + 1);
}

std::string decodeHtmlEntities(std::string s) {
    auto rep = [&](const char* from, const char* to) {
        size_t p = 0;
        size_t flen = std::strlen(from);
        size_t tlen = std::strlen(to);
        while ((p = s.find(from, p)) != std::string::npos) {
            s.replace(p, flen, to);
            p += tlen;
        }
    };
    rep("&quot;", "\"");
    rep("&#39;", "'");
    rep("&#x27;", "'");
    rep("&apos;", "'");
    rep("&amp;", "&");
    rep("&mdash;", "-");
    rep("&ndash;", "-");
    rep("&hellip;", "...");
    rep("&nbsp;", " ");
    std::string clean;
    clean.reserve(s.size());
    bool prevSpace = true;
    for (unsigned char c : s) {
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!prevSpace) { clean.push_back(' '); prevSpace = true; }
        } else if (c >= 0x20) {
            clean.push_back(static_cast<char>(c));
            prevSpace = false;
        }
    }
    if (!clean.empty() && clean.back() == ' ') clean.pop_back();
    return clean;
}

size_t curlWriteString(void* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    if (out->size() + size * nmemb > 512 * 1024) return 0;
    out->append(static_cast<const char*>(ptr), size * nmemb);
    return size * nmemb;
}

struct FileWriteCtx {
    FILE* f = nullptr;
    size_t total = 0;
    std::atomic<bool>* stopFlag = nullptr;
};

size_t curlWriteFile(void* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* ctx = static_cast<FileWriteCtx*>(userdata);
    if (ctx->stopFlag && ctx->stopFlag->load()) return 0;
    size_t bytes = size * nmemb;
    if (ctx->total + bytes > 4 * 1024 * 1024) return 0;
    size_t w = std::fwrite(ptr, 1, bytes, ctx->f);
    ctx->total += w;
    return w;
}

void configureCommonCurl(CURL* curl, long timeoutSec) {
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeoutSec);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "MonolithNX/1.0");
    curl_easy_setopt(curl, CURLOPT_TCP_KEEPALIVE, 1L);
}

bool httpGetString(CURL* curl, const std::string& url, std::string& outBody, long timeoutSec, std::atomic<bool>* stopFlag) {
    if (!curl || (stopFlag && stopFlag->load())) return false;
    outBody.clear();
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteString);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &outBody);
    configureCommonCurl(curl, timeoutSec);

    CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    return (res == CURLE_OK && httpCode >= 200 && httpCode < 300 && !outBody.empty());
}

bool httpDownloadImage(CURL* curl, const std::string& url, const std::string& destPath, std::atomic<bool>* stopFlag) {
    if (!curl || (stopFlag && stopFlag->load())) return false;
    std::string tmpPath = destPath + ".tmp";
    FILE* f = std::fopen(tmpPath.c_str(), "wb");
    if (!f) return false;

    FileWriteCtx ctx { f, 0, stopFlag };
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteFile);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    configureCommonCurl(curl, 12L);

    CURLcode res = curl_easy_perform(curl);
    long httpCode = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
    std::fclose(f);

    bool validImg = false;
    if (res == CURLE_OK && httpCode >= 200 && httpCode < 300 && ctx.total >= 1024) {
        FILE* chk = std::fopen(tmpPath.c_str(), "rb");
        if (chk) {
            unsigned char magic[4] {};
            if (std::fread(magic, 1, 4, chk) == 4) {
                if ((magic[0] == 0xFF && magic[1] == 0xD8) ||
                    (magic[0] == 0x89 && magic[1] == 0x50 && magic[2] == 0x4E && magic[3] == 0x47)) {
                    validImg = true;
                }
            }
            std::fclose(chk);
        }
    }

    if (validImg) {
        std::remove(destPath.c_str());
        std::rename(tmpPath.c_str(), destPath.c_str());
        return true;
    }

    std::remove(tmpPath.c_str());
    return false;
}

bool saveCachedMetaJson(const GameMetadataRecord& rec) {
    mkdir(CONFIG_DIR, 0777);
    mkdir(META_DIR, 0777);
    std::string path = std::string(META_DIR) + "/" + rec.titleIdHex + ".json";
    std::ofstream f(path, std::ios::trunc);
    if (!f.is_open()) return false;
    f << "{\n";
    f << "  \"id\": \"" << jsonEscape(rec.titleIdHex) << "\",\n";
    f << "  \"name\": \"" << jsonEscape(rec.name) << "\",\n";
    f << "  \"publisher\": \"" << jsonEscape(rec.publisher) << "\",\n";
    f << "  \"genre\": \"" << jsonEscape(rec.genre) << "\",\n";
    f << "  \"releaseYear\": \"" << jsonEscape(rec.releaseYear) << "\",\n";
    f << "  \"players\": " << rec.players << ",\n";
    f << "  \"description\": \"" << jsonEscape(rec.description) << "\"\n";
    f << "}\n";
    return true;
}

bool fetchFromTinfoilDirect(CURL* curl, const std::string& tid, GameMetadataRecord& out, std::atomic<bool>* stopFlag) {
    std::string html;
    std::string url = "https://tinfoil.media/Title/" + tid;
    if (!httpGetString(curl, url, html, 8L, stopFlag)) return false;

    auto extractMeta = [&](const std::string& attrName) -> std::string {
        size_t pos = html.find(attrName);
        if (pos == std::string::npos) return "";
        size_t cPos = html.find("content=\"", pos);
        if (cPos == std::string::npos || cPos - pos > 120) return "";
        cPos += 9;
        size_t end = html.find('"', cPos);
        if (end == std::string::npos) return "";
        return decodeHtmlEntities(html.substr(cPos, end - cPos));
    };

    std::string desc = extractMeta("name=\"description\"");
    if (desc.empty()) desc = extractMeta("property=\"og:description\"");
    if (desc.size() > 24 && desc.find("Nintendo Switch Title Database") == std::string::npos) {
        if (desc.size() > 420) {
            size_t cut = desc.rfind(' ', 415);
            desc = desc.substr(0, cut > 200 ? cut : 415) + "...";
        }
        out.description = desc;
        return true;
    }
    return false;
}

} // namespace

bool loadCachedGameMetadata(const std::string& titleIdHex, GameMetadataRecord& out) {
    out = GameMetadataRecord{};
    out.titleIdHex = titleIdHex;

    std::string bannerPath = std::string(ART_DIR) + "/" + titleIdHex + "_banner.jpg";
    std::string legacyArt  = std::string(ART_DIR) + "/" + titleIdHex + ".jpg";
    std::string boxPath    = std::string(ART_DIR) + "/" + titleIdHex + "_box.jpg";

    if (fileExistsNonEmpty(bannerPath)) out.bannerPath = bannerPath;
    else if (fileExistsNonEmpty(legacyArt)) out.bannerPath = legacyArt;

    if (fileExistsNonEmpty(boxPath)) out.boxArtPath = boxPath;

    std::string metaPath = std::string(META_DIR) + "/" + titleIdHex + ".json";
    std::ifstream f(metaPath);
    if (!f.is_open()) {
        return (!out.bannerPath.empty() || !out.boxArtPath.empty());
    }

    std::stringstream ss;
    ss << f.rdbuf();
    std::string body = ss.str();

    out.name        = jsonUnescapeStr(body, "name");
    out.description = jsonUnescapeStr(body, "description");
    out.publisher   = jsonUnescapeStr(body, "publisher");
    out.genre       = jsonUnescapeStr(body, "genre");
    out.releaseYear = jsonUnescapeStr(body, "releaseYear");
    out.players     = jsonIntField(body, "players");

    return (!out.name.empty() || !out.description.empty() || !out.bannerPath.empty() || !out.boxArtPath.empty());
}

GameMetadataClient::~GameMetadataClient() {
    stop();
}

void GameMetadataClient::stop() {
    m_stop.store(true);
    m_lanStop.store(true);
    if (m_worker.joinable()) {
        m_worker.join();
    }
    if (m_lanWorker.joinable()) {
        m_lanWorker.join();
    }
    m_syncing.store(false);
}

std::vector<GameMetadataRecord> GameMetadataClient::consumeUpdates() {
    std::lock_guard<std::mutex> lk(m_mutex);
    std::vector<GameMetadataRecord> out;
    out.swap(m_updates);
    return out;
}

void GameMetadataClient::syncAsync(const std::string& pcServerUrl, const std::vector<GameEntry>& games, bool forceRefresh) {
    stop();
    if (games.empty()) return;

    mkdir(CONFIG_DIR, 0777);
    mkdir(ART_DIR, 0777);
    mkdir(META_DIR, 0777);

    struct Target {
        std::string tid;
        std::string name;
        bool needMeta;
        bool needBanner;
        bool needBox;
    };
    std::vector<Target> queue;
    queue.reserve(games.size());

    for (const auto& g : games) {
        if (g.titleIdHex.size() != 16) continue;
        std::string bannerPath = std::string(ART_DIR) + "/" + g.titleIdHex + "_banner.jpg";
        std::string boxPath    = std::string(ART_DIR) + "/" + g.titleIdHex + "_box.jpg";
        bool isFallbackName = (g.name.empty() || g.name.rfind("Switch Title ", 0) == 0);
        bool needMeta   = forceRefresh || !g.hasRealMeta || isFallbackName;
        bool needBanner = forceRefresh || !fileExistsNonEmpty(bannerPath);
        bool needBox    = forceRefresh || !fileExistsNonEmpty(boxPath);
        if (needMeta || needBanner || needBox) {
            queue.push_back({ g.titleIdHex, isFallbackName ? std::string() : g.name, needMeta, needBanner, needBox });
        }
    }
    if (queue.empty()) return;

    std::string baseUrl = pcServerUrl;
    while (!baseUrl.empty() && baseUrl.back() == '/') baseUrl.pop_back();

    m_stop.store(false);
    m_syncing.store(true);
    m_syncedCount.store(0);
    m_totalToSync.store(static_cast<int>(queue.size()));

    m_worker = std::thread([this, baseUrl, queue = std::move(queue)]() {
        // Reuse a single persistent CURL handle across the entire batch for HTTP/1.1 Keep-Alive!
        CURL* curl = curl_easy_init();
        if (!curl) {
            m_syncing.store(false);
            return;
        }

        bool pcOnline = false;
        if (!baseUrl.empty()) {
            std::string probe;
            pcOnline = httpGetString(curl, baseUrl + "/api/meta?ids=", probe, 3L, &m_stop);
        }

        for (const auto& item : queue) {
            if (m_stop.load()) break;

            GameMetadataRecord rec;
            loadCachedGameMetadata(item.tid, rec);
            bool changed = false;
            std::string nameQuery = item.name.empty() ? "" : ("name=" + urlEncode(item.name));

            // 1. Fetch real eShop metadata (TID lookup across US/GB/AU + normalized game-name fallback!)
            if (item.needMeta) {
                bool gotMeta = false;
                if (pcOnline) {
                    std::string body;
                    std::string metaUrl = baseUrl + "/api/meta/" + item.tid;
                    if (!nameQuery.empty()) metaUrl += "?" + nameQuery;
                    if (httpGetString(curl, metaUrl, body, 6L, &m_stop)) {
                        std::string nm   = jsonUnescapeStr(body, "name");
                        std::string desc = jsonUnescapeStr(body, "description");
                        if (!nm.empty()) rec.name = nm;
                        if (!desc.empty()) {
                            rec.description = desc;
                            rec.publisher   = jsonUnescapeStr(body, "publisher");
                            rec.genre       = jsonUnescapeStr(body, "genre");
                            rec.releaseYear = jsonUnescapeStr(body, "releaseYear");
                            rec.players     = jsonIntField(body, "players");
                            gotMeta = true;
                        } else if (!nm.empty()) {
                            std::string pub = jsonUnescapeStr(body, "publisher");
                            if (!pub.empty()) rec.publisher = pub;
                            gotMeta = true;
                        }
                    }
                }
                if (!gotMeta && !m_stop.load()) {
                    gotMeta = fetchFromTinfoilDirect(curl, item.tid, rec, &m_stop);
                }
                if (gotMeta) {
                    saveCachedMetaJson(rec);
                    changed = true;
                }
            }

            // 2. Fetch HD 16:9 eShop Widescreen Banner
            if (item.needBanner && !m_stop.load()) {
                std::string bannerPath = std::string(ART_DIR) + "/" + item.tid + "_banner.jpg";
                bool ok = false;
                if (pcOnline) {
                    std::string artUrl = baseUrl + "/api/art/" + item.tid + "?type=banner";
                    if (!nameQuery.empty()) artUrl += "&" + nameQuery;
                    ok = httpDownloadImage(curl, artUrl, bannerPath, &m_stop);
                }
                if (!ok && !m_stop.load()) {
                    ok = httpDownloadImage(curl, "https://tinfoil.media/ti/" + item.tid + "/1280/720/", bannerPath, &m_stop);
                }
                if (ok) {
                    rec.bannerPath = bannerPath;
                    changed = true;
                }
            }

            // 3. Fetch HD Official Box Art Cover
            if (item.needBox && !m_stop.load()) {
                std::string boxPath = std::string(ART_DIR) + "/" + item.tid + "_box.jpg";
                bool ok = false;
                if (pcOnline) {
                    std::string artUrl = baseUrl + "/api/art/" + item.tid + "?type=icon";
                    if (!nameQuery.empty()) artUrl += "&" + nameQuery;
                    ok = httpDownloadImage(curl, artUrl, boxPath, &m_stop);
                }
                if (!ok && !m_stop.load()) {
                    ok = httpDownloadImage(curl, "https://tinfoil.media/ti/" + item.tid + "/512/512/", boxPath, &m_stop);
                }
                if (ok) {
                    rec.boxArtPath = boxPath;
                    changed = true;
                }
            }

            if (changed) {
                std::lock_guard<std::mutex> lk(m_mutex);
                m_updates.push_back(std::move(rec));
            }
            m_syncedCount.fetch_add(1);
        }

        curl_easy_cleanup(curl);
        m_syncing.store(false);
    });
}

void GameMetadataClient::syncLanArtAsync(const std::string& pcServerUrl, const std::vector<LanGameEntry>& lanGames) {
    m_lanStop.store(true);
    if (m_lanWorker.joinable()) m_lanWorker.join();
    if (lanGames.empty() || pcServerUrl.empty()) return;

    mkdir(CONFIG_DIR, 0777);
    mkdir(ART_DIR, 0777);

    struct LanArtTarget {
        std::string tid;
        std::string name;
        bool needBanner;
        bool needBox;
    };
    std::vector<LanArtTarget> queue;
    for (const auto& g : lanGames) {
        std::string tid = g.artIdHex.size() == 16 ? g.artIdHex : g.baseTitleIdHex;
        if (tid.size() != 16) continue;
        std::string bannerPath = std::string(ART_DIR) + "/" + tid + "_banner.jpg";
        std::string boxPath    = std::string(ART_DIR) + "/" + tid + "_box.jpg";
        bool needB = !fileExistsNonEmpty(bannerPath);
        bool needX = !fileExistsNonEmpty(boxPath);
        if (needB || needX) {
            queue.push_back({ tid, g.title, needB, needX });
        }
    }
    if (queue.empty()) return;

    std::string baseUrl = pcServerUrl;
    while (!baseUrl.empty() && baseUrl.back() == '/') baseUrl.pop_back();

    m_lanStop.store(false);
    m_lanWorker = std::thread([this, baseUrl, queue = std::move(queue)]() {
        CURL* curl = curl_easy_init();
        if (!curl) return;

        for (const auto& item : queue) {
            if (m_lanStop.load()) break;
            GameMetadataRecord rec;
            rec.titleIdHex = item.tid;
            bool changed = false;
            std::string nameQuery = item.name.empty() ? "" : ("&name=" + urlEncode(item.name));

            if (item.needBanner && !m_lanStop.load()) {
                std::string bp = std::string(ART_DIR) + "/" + item.tid + "_banner.jpg";
                if (httpDownloadImage(curl, baseUrl + "/api/art/" + item.tid + "?type=banner" + nameQuery, bp, &m_lanStop)) {
                    rec.bannerPath = bp;
                    changed = true;
                }
            }
            if (item.needBox && !m_lanStop.load()) {
                std::string xp = std::string(ART_DIR) + "/" + item.tid + "_box.jpg";
                if (httpDownloadImage(curl, baseUrl + "/api/art/" + item.tid + "?type=icon" + nameQuery, xp, &m_lanStop)) {
                    rec.boxArtPath = xp;
                    changed = true;
                }
            }
            if (changed) {
                std::lock_guard<std::mutex> lk(m_mutex);
                m_updates.push_back(std::move(rec));
            }
        }
        curl_easy_cleanup(curl);
    });
}

} // namespace monolith
