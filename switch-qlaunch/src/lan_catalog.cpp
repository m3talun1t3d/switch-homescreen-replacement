#include "lan_catalog.hpp"
#include "config.hpp"
#include "titles.hpp"

#include <curl/curl.h>
#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>

namespace monolith {

LanCatalogClient::~LanCatalogClient() {
    stop();
}

void LanCatalogClient::stop() {
    m_stop.store(true);
    if (m_worker.joinable()) m_worker.join();
    m_loading.store(false);
}

static int curlLanProgressCb(void* clientp, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    auto* stopFlag = static_cast<std::atomic<bool>*>(clientp);
    return (stopFlag && stopFlag->load()) ? 1 : 0;
}

static size_t curlWriteStr(void* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    out->append(static_cast<const char*>(ptr), size * nmemb);
    return size * nmemb;
}

static std::string jsonStrField(const std::string& obj, const std::string& key) {
    std::string k = "\"" + key + "\"";
    size_t p = obj.find(k);
    if (p == std::string::npos) return "";
    p = obj.find(':', p + k.size());
    if (p == std::string::npos) return "";
    p = obj.find('"', p);
    if (p == std::string::npos) return "";
    std::string out;
    for (size_t i = p + 1; i < obj.size(); ++i) {
        if (obj[i] == '\\' && i + 1 < obj.size()) {
            char esc = obj[++i];
            if (esc == 'n' || esc == 'r' || esc == 't') out.push_back(' ');
            else if (esc == '"' || esc == '\\' || esc == '/') out.push_back(esc);
            else if (esc == 'u' && i + 4 < obj.size()) {
                unsigned int cp = 0;
                std::sscanf(obj.substr(i + 1, 4).c_str(), "%4x", &cp);
                i += 4;
                if (cp == 0x2018 || cp == 0x2019) out.push_back('\'');
                else if (cp == 0x201C || cp == 0x201D) out.push_back('"');
                else if (cp == 0x2013 || cp == 0x2014) out += "-";
                else if (cp == 0x2026) out += "...";
                else if (cp == 0x2022) out += "\xE2\x80\xA2";
                else if (cp == 0x2122 || cp == 0x00AE) { /* strip TM/R */ }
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
        } else if (obj[i] == '"') {
            break;
        } else {
            out.push_back(obj[i]);
        }
    }
    return out;
}

static double jsonNumField(const std::string& obj, const std::string& key) {
    std::string k = "\"" + key + "\"";
    size_t p = obj.find(k);
    if (p == std::string::npos) return 0.0;
    p = obj.find(':', p + k.size());
    if (p == std::string::npos) return 0.0;
    return std::strtod(obj.c_str() + p + 1, nullptr);
}

static bool jsonBoolField(const std::string& obj, const std::string& key) {
    std::string k = "\"" + key + "\"";
    size_t p = obj.find(k);
    if (p == std::string::npos) return false;
    p = obj.find(':', p + k.size());
    if (p == std::string::npos) return false;
    size_t t = obj.find("true", p);
    size_t f = obj.find("false", p);
    if (t == std::string::npos) return false;
    return (f == std::string::npos || t < f) && (t - p < 12);
}

// Finds matching closing '}' or ']' respecting nested braces & strings
static size_t findMatchingDelim(const std::string& s, size_t openPos, char openCh, char closeCh) {
    int depth = 0;
    bool inStr = false;
    for (size_t i = openPos; i < s.size(); ++i) {
        char c = s[i];
        if (inStr) {
            if (c == '\\') { ++i; continue; }
            if (c == '"') inStr = false;
        } else {
            if (c == '"') inStr = true;
            else if (c == openCh) depth++;
            else if (c == closeCh) {
                depth--;
                if (depth == 0) return i;
            }
        }
    }
    return std::string::npos;
}

void LanCatalogClient::evaluateGameStatus(LanGameEntry& g, const InstalledInventory& inv) {
    g.missingFiles.clear();
    u64 missingBytes = 0;

    bool baseInstalled = (g.baseTitleId != 0 && inv.baseIds.count(g.baseTitleId) > 0);
    u32 curPatchVer = 0;
    if (baseInstalled) {
        auto it = inv.patchVersions.find(g.baseTitleId);
        if (it != inv.patchVersions.end()) curPatchVer = it->second;
    }

    bool hasMissingBase = false;
    bool hasMissingUpdate = false;
    int missingDlc = 0;

    for (const auto& f : g.files) {
        if (f.kind == "base") {
            if (!baseInstalled) {
                g.missingFiles.push_back(f);
                missingBytes += f.sizeBytes;
                hasMissingBase = true;
            }
        } else if (f.kind == "update") {
            if (!baseInstalled || f.version > curPatchVer) {
                g.missingFiles.push_back(f);
                missingBytes += f.sizeBytes;
                hasMissingUpdate = true;
            }
        } else if (f.kind == "dlc") {
            bool dlcInstalled = (f.titleId != 0 && inv.dlcIds.count(f.titleId) > 0);
            if (!baseInstalled || !dlcInstalled) {
                g.missingFiles.push_back(f);
                missingBytes += f.sizeBytes;
                missingDlc++;
            }
        }
    }

    g.missingSizeGB = static_cast<double>(missingBytes) / (1024.0 * 1024.0 * 1024.0);

    // Build friendly summary without technical clutter
    std::vector<std::string> parts;
    if (g.hasBase) parts.push_back("Game");
    if (g.hasUpdate) parts.push_back("Update");
    if (g.dlcCount > 0) parts.push_back(std::to_string(g.dlcCount) + " DLC");
    g.contentSummary.clear();
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) g.contentSummary += " + ";
        g.contentSummary += parts[i];
    }

    if (!baseInstalled) {
        g.state = LanInstallState::NotInstalled;
        g.statusBadge = "Not Installed";
    } else if (hasMissingUpdate || missingDlc > 0) {
        g.state = LanInstallState::UpdateAvailable;
        if (hasMissingUpdate && missingDlc > 0) g.statusBadge = "Update + DLC Available";
        else if (hasMissingUpdate) g.statusBadge = "Update Available";
        else g.statusBadge = "DLC Available";
    } else {
        g.state = LanInstallState::UpToDate;
        g.statusBadge = "Installed";
    }
    (void)hasMissingBase;
}

void LanCatalogClient::refreshAsync(const std::string& pcServerUrl, const InstalledInventory& inv) {
    if (m_loading.load()) return;
    if (m_worker.joinable()) m_worker.join();

    m_stop.store(false);
    m_loading.store(true);
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_status = "Connecting to " + pcServerUrl + "...";
    }

    std::string url = pcServerUrl;
    while (!url.empty() && url.back() == '/') url.pop_back();
    std::string catalogUrl = url + "/api/catalog.json";

    m_worker = std::thread([this, catalogUrl, inv]() {
        std::string response;
        CURL* curl = curl_easy_init();
        CURLcode res = CURLE_FAILED_INIT;

        if (curl) {
            curl_easy_setopt(curl, CURLOPT_URL, catalogUrl.c_str());
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curlWriteStr);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 3L);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, 8L);
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
            curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curlLanProgressCb);
            curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &m_stop);
            res = curl_easy_perform(curl);
            curl_easy_cleanup(curl);
        }

        if (res == CURLE_OK && !response.empty()) {
            parseCatalogJson(response, inv);
            m_connected.store(true);
        } else {
            m_connected.store(false);
            std::lock_guard<std::mutex> lk(m_mutex);
            m_status = "PC server offline — start start_game_server.bat on your PC";
        }
        m_loading.store(false);
    });
}

void LanCatalogClient::parseCatalogJson(const std::string& json, const InstalledInventory& inv) {
    std::vector<LanGameEntry> parsed;
    size_t arrKey = json.find("\"games\"");
    if (arrKey != std::string::npos) {
        size_t lb = json.find('[', arrKey);
        size_t rb = (lb != std::string::npos) ? findMatchingDelim(json, lb, '[', ']') : std::string::npos;
        if (lb != std::string::npos && rb != std::string::npos) {
            size_t pos = lb + 1;
            while (pos < rb) {
                size_t ob = json.find('{', pos);
                if (ob == std::string::npos || ob >= rb) break;
                size_t cb = findMatchingDelim(json, ob, '{', '}');
                if (cb == std::string::npos || cb > rb) break;

                std::string obj = json.substr(ob, cb - ob + 1);
                LanGameEntry item;
                item.baseTitleIdHex = jsonStrField(obj, "baseId");
                item.artIdHex       = jsonStrField(obj, "artId");
                if (item.artIdHex.empty()) item.artIdHex = item.baseTitleIdHex;
                item.baseTitleId    = parseTitleIdHex(item.baseTitleIdHex);
                item.title          = jsonStrField(obj, "title");
                item.publisher      = jsonStrField(obj, "publisher");
                item.genre          = jsonStrField(obj, "genre");
                item.releaseYear    = jsonStrField(obj, "releaseYear");
                item.players        = static_cast<int>(jsonNumField(obj, "players"));
                item.description    = jsonStrField(obj, "description");
                item.hasBase        = jsonBoolField(obj, "hasBase");
                item.hasUpdate      = jsonBoolField(obj, "hasUpdate");
                item.updateVersion  = static_cast<u32>(jsonNumField(obj, "updateVersion"));
                item.dlcCount       = static_cast<int>(jsonNumField(obj, "dlcCount"));
                item.totalSizeBytes = static_cast<u64>(jsonNumField(obj, "totalSize"));
                item.sizeGB         = jsonNumField(obj, "sizeGB");

                // Deterministic Cinema accent & check if HD banner/box art is already cached on SD
                static const SDL_Color palette[] = {
                    {56, 189, 248, 255}, {245, 158, 11, 255}, {192, 132, 252, 255},
                    {45, 212, 191, 255}, {251, 113, 133, 255}, {96, 165, 250, 255}
                };
                u64 seed = item.baseTitleId ? item.baseTitleId : static_cast<u64>(parsed.size());
                item.accentColor = palette[seed % 6];
                if (item.artIdHex.size() == 16) {
                    struct stat ast {};
                    std::string bp = std::string(ART_DIR) + "/" + item.artIdHex + "_banner.jpg";
                    std::string xp = std::string(ART_DIR) + "/" + item.artIdHex + "_box.jpg";
                    if (stat(bp.c_str(), &ast) == 0 && ast.st_size >= 1024) item.bannerPath = bp;
                    if (stat(xp.c_str(), &ast) == 0 && ast.st_size >= 1024) item.boxArtPath = xp;
                }

                // Parse nested "files": [ { ... }, ... ]
                size_t fKey = obj.find("\"files\"");
                if (fKey != std::string::npos) {
                    size_t flb = obj.find('[', fKey);
                    size_t frb = (flb != std::string::npos) ? findMatchingDelim(obj, flb, '[', ']') : std::string::npos;
                    if (flb != std::string::npos && frb != std::string::npos) {
                        size_t fpos = flb + 1;
                        while (fpos < frb) {
                            size_t fob = obj.find('{', fpos);
                            if (fob == std::string::npos || fob >= frb) break;
                            size_t fcb = findMatchingDelim(obj, fob, '{', '}');
                            if (fcb == std::string::npos || fcb > frb) break;
                            std::string fobj = obj.substr(fob, fcb - fob + 1);

                            LanContentFile cf;
                            cf.titleIdHex = jsonStrField(fobj, "id");
                            cf.titleId    = parseTitleIdHex(cf.titleIdHex);
                            cf.kind       = jsonStrField(fobj, "kind");
                            cf.version    = static_cast<u32>(jsonNumField(fobj, "version"));
                            cf.sizeBytes  = static_cast<u64>(jsonNumField(fobj, "size"));
                            cf.ext        = jsonStrField(fobj, "ext");
                            cf.urlPath    = jsonStrField(fobj, "url");
                            if (!cf.urlPath.empty()) item.files.push_back(std::move(cf));
                            fpos = fcb + 1;
                        }
                    }
                }

                if (!item.title.empty() && !item.files.empty()) {
                    evaluateGameStatus(item, inv);
                    parsed.push_back(std::move(item));
                }
                pos = cb + 1;
            }
        }
    }

    int updatesCount = 0;
    for (const auto& g : parsed) {
        if (g.state == LanInstallState::UpdateAvailable) updatesCount++;
    }

    std::lock_guard<std::mutex> lk(m_mutex);
    m_games = std::move(parsed);
    m_status = "Connected • " + std::to_string(m_games.size()) + " games";
    if (updatesCount > 0) m_status += " (" + std::to_string(updatesCount) + " updates available)";
    m_generation.fetch_add(1);
}

void LanCatalogClient::recomputeStatuses(const InstalledInventory& inv) {
    std::lock_guard<std::mutex> lk(m_mutex);
    int updatesCount = 0;
    for (auto& g : m_games) {
        evaluateGameStatus(g, inv);
        if (g.state == LanInstallState::UpdateAvailable) updatesCount++;
    }
    if (m_connected.load()) {
        m_status = "Connected • " + std::to_string(m_games.size()) + " games";
        if (updatesCount > 0) m_status += " (" + std::to_string(updatesCount) + " updates available)";
    }
}

std::string LanCatalogClient::statusMessage() const {
    std::lock_guard<std::mutex> lk(m_mutex);
    return m_status;
}

std::vector<LanGameEntry> LanCatalogClient::games() const {
    std::lock_guard<std::mutex> lk(m_mutex);
    return m_games;
}

} // namespace monolith
