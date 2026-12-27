#include "titles.hpp"
#include "config.hpp"
#include "metadata.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

namespace monolith {

std::string formatTitleIdHex(u64 tid) {
    char buf[20];
    std::snprintf(buf, sizeof(buf), "%016lX", tid);
    return std::string(buf);
}

u64 parseTitleIdHex(const std::string& hex) {
    if (hex.empty()) return 0;
    u64 val = 0;
    std::sscanf(hex.c_str(), "%lx", &val);
    return val;
}

static SDL_Color pickAccentForId(u64 seed) {
    static const SDL_Color palette[] = {
        {56, 189, 248, 255},  // cyan
        {245, 158, 11, 255},  // gold
        {192, 132, 252, 255}, // violet
        {45, 212, 191, 255},  // teal
        {251, 113, 133, 255}, // rose
        {96, 165, 250, 255},  // blue
    };
    return palette[seed % (sizeof(palette) / sizeof(palette[0]))];
}

static const char* TITLES_CACHE_PATH = "sdmc:/monolith/cache/titles_v1.bin";
static constexpr uint32_t TITLES_CACHE_MAGIC = 0x4D544C43; // 'MTLC'

static void writeCacheStr(FILE* f, const std::string& s) {
    uint32_t len = static_cast<uint32_t>(s.size());
    std::fwrite(&len, sizeof(len), 1, f);
    if (len > 0) std::fwrite(s.data(), 1, len, f);
}

static bool readCacheStr(FILE* f, std::string& out) {
    uint32_t len = 0;
    if (std::fread(&len, sizeof(len), 1, f) != 1 || len > 16384) return false;
    out.resize(len);
    if (len > 0 && std::fread(&out[0], 1, len, f) != len) return false;
    return true;
}

void saveTitlesCache(const std::vector<GameEntry>& games) {
    mkdir("sdmc:/monolith", 0777);
    mkdir("sdmc:/monolith/cache", 0777);
    std::string tmp = std::string(TITLES_CACHE_PATH) + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return;

    uint32_t magic = TITLES_CACHE_MAGIC;
    uint32_t ver = 1;
    uint32_t cnt = static_cast<uint32_t>(games.size());
    std::fwrite(&magic, sizeof(magic), 1, f);
    std::fwrite(&ver, sizeof(ver), 1, f);
    std::fwrite(&cnt, sizeof(cnt), 1, f);

    for (const auto& g : games) {
        std::fwrite(&g.titleId, sizeof(g.titleId), 1, f);
        int32_t pl = g.players;
        uint8_t metaFlag = g.hasRealMeta ? 1 : 0;
        std::fwrite(&pl, sizeof(pl), 1, f);
        std::fwrite(&metaFlag, sizeof(metaFlag), 1, f);
        writeCacheStr(f, g.name);
        writeCacheStr(f, g.publisher);
        writeCacheStr(f, g.displayVersion);
        writeCacheStr(f, g.genre);
        writeCacheStr(f, g.releaseYear);
        writeCacheStr(f, g.description);
        writeCacheStr(f, g.customArtPath);
        writeCacheStr(f, g.boxArtPath);
        writeCacheStr(f, g.iconCachePath);
    }
    std::fclose(f);
    std::remove(TITLES_CACHE_PATH);
    std::rename(tmp.c_str(), TITLES_CACHE_PATH);
}

void invalidateTitlesCache() {
    std::remove(TITLES_CACHE_PATH);
}

static std::unordered_map<u64, GameEntry> loadTitlesCacheMap() {
    std::unordered_map<u64, GameEntry> map;
    FILE* f = std::fopen(TITLES_CACHE_PATH, "rb");
    if (!f) return map;

    uint32_t magic = 0, ver = 0, cnt = 0;
    if (std::fread(&magic, sizeof(magic), 1, f) != 1 ||
        std::fread(&ver, sizeof(ver), 1, f) != 1 ||
        std::fread(&cnt, sizeof(cnt), 1, f) != 1 ||
        magic != TITLES_CACHE_MAGIC || ver != 1 || cnt > 1024) {
        std::fclose(f);
        return map;
    }

    map.reserve(cnt);
    for (uint32_t i = 0; i < cnt; ++i) {
        GameEntry g;
        int32_t pl = 0;
        uint8_t metaFlag = 0;
        if (std::fread(&g.titleId, sizeof(g.titleId), 1, f) != 1 ||
            std::fread(&pl, sizeof(pl), 1, f) != 1 ||
            std::fread(&metaFlag, sizeof(metaFlag), 1, f) != 1 ||
            !readCacheStr(f, g.name) ||
            !readCacheStr(f, g.publisher) ||
            !readCacheStr(f, g.displayVersion) ||
            !readCacheStr(f, g.genre) ||
            !readCacheStr(f, g.releaseYear) ||
            !readCacheStr(f, g.description) ||
            !readCacheStr(f, g.customArtPath) ||
            !readCacheStr(f, g.boxArtPath) ||
            !readCacheStr(f, g.iconCachePath)) {
            map.clear();
            break;
        }
        g.titleIdHex = formatTitleIdHex(g.titleId);
        g.players = pl;
        g.hasRealMeta = (metaFlag != 0);
        g.accentColor = pickAccentForId(g.titleId);
        map[g.titleId] = std::move(g);
    }
    std::fclose(f);
    return map;
}

std::vector<GameEntry> scanInstalledGames(const AppConfig& cfg) {
    std::vector<GameEntry> out;

    constexpr s32 MAX_RECORDS = 512;
    std::vector<NsApplicationRecord> records(MAX_RECORDS);
    s32 total = 0;

    Result rc = nsListApplicationRecord(records.data(), MAX_RECORDS, 0, &total);
    if (R_FAILED(rc) || total <= 0) {
        return out;
    }

    auto cachedMap = loadTitlesCacheMap();
    bool cacheDirty = false;
    NsApplicationControlData* ctrl = nullptr;
    out.reserve(static_cast<size_t>(total));

    for (s32 i = 0; i < total; ++i) {
        u64 tid = records[i].application_id;
        if (tid == 0) continue;

        auto it = cachedMap.find(tid);
        if (it != cachedMap.end() && it->second.name.rfind("Switch Title ", 0) != 0) {
            GameEntry entry = std::move(it->second);
            entry.favorite = (cfg.favorites.count(entry.titleIdHex) > 0);
            out.push_back(std::move(entry));
            continue;
        }

        // Cache miss (first boot or newly installed game): query Horizon ns & persist icon to SD
        cacheDirty = true;
        if (!ctrl) ctrl = new NsApplicationControlData();
        std::memset(ctrl, 0, sizeof(NsApplicationControlData));
        u64 actualSize = 0;
        Result crc = nsGetApplicationControlData(NsApplicationControlSource_Storage, tid, ctrl, sizeof(NsApplicationControlData), &actualSize);

        GameEntry entry;
        entry.titleId = tid;
        entry.titleIdHex = formatTitleIdHex(tid);
        entry.favorite = (cfg.favorites.count(entry.titleIdHex) > 0);
        entry.accentColor = pickAccentForId(tid);

        if (R_SUCCEEDED(crc) && actualSize > sizeof(NacpStruct)) {
            NacpLanguageEntry* lang = nullptr;
            if (R_SUCCEEDED(nacpGetLanguageEntry(&ctrl->nacp, &lang)) && lang && lang->name[0] != '\0') {
                entry.name = lang->name;
                entry.publisher = lang->author;
            }
            if (entry.name.empty()) {
                for (int j = 0; j < 16; ++j) {
                    if (ctrl->nacp.lang[j].name[0] != '\0') {
                        entry.name = ctrl->nacp.lang[j].name;
                        if (entry.publisher.empty() && ctrl->nacp.lang[j].author[0] != '\0') {
                            entry.publisher = ctrl->nacp.lang[j].author;
                        }
                        break;
                    }
                }
            }
            if (ctrl->nacp.display_version[0] != '\0') {
                entry.displayVersion = ctrl->nacp.display_version;
            }

            size_t iconSize = actualSize - sizeof(NacpStruct);
            if (iconSize > 0 && iconSize <= sizeof(ctrl->icon)) {
                mkdir("sdmc:/monolith", 0777);
                mkdir("sdmc:/monolith/cache", 0777);
                mkdir("sdmc:/monolith/cache/icons", 0777);
                std::string icPath = "sdmc:/monolith/cache/icons/" + entry.titleIdHex + ".jpg";
                if (FILE* icf = std::fopen(icPath.c_str(), "wb")) {
                    if (std::fwrite(ctrl->icon, 1, iconSize, icf) == iconSize) {
                        entry.iconCachePath = icPath;
                    }
                    std::fclose(icf);
                }
                if (entry.iconCachePath.empty()) {
                    entry.iconJpeg.assign(ctrl->icon, ctrl->icon + iconSize);
                }
            }
        }

        if (entry.name.empty()) {
            entry.name = "Switch Title " + entry.titleIdHex.substr(10);
        }

        GameMetadataRecord cached {};
        if (loadCachedGameMetadata(entry.titleIdHex, cached)) {
            if ((entry.name.empty() || entry.name.rfind("Switch Title ", 0) == 0) && !cached.name.empty()) {
                entry.name = cached.name;
            }
            if (!cached.description.empty()) {
                entry.description = cached.description;
                entry.hasRealMeta = true;
            }
            if (!cached.genre.empty()) entry.genre = cached.genre;
            if (!cached.releaseYear.empty()) entry.releaseYear = cached.releaseYear;
            if (cached.players > 0) entry.players = cached.players;
            if (entry.publisher.empty() && !cached.publisher.empty()) entry.publisher = cached.publisher;
            if (!cached.bannerPath.empty()) entry.customArtPath = cached.bannerPath;
            if (!cached.boxArtPath.empty()) entry.boxArtPath = cached.boxArtPath;
        }

        if (entry.description.empty()) {
            if (!entry.publisher.empty()) {
                entry.description = "Fetching game info for " + entry.name + " (" + entry.publisher + ")...";
            } else {
                entry.description = "Fetching game description & artwork...";
            }
        }

        out.push_back(std::move(entry));
    }
    if (ctrl) delete ctrl;

    if (cacheDirty || out.size() != cachedMap.size()) {
        saveTitlesCache(out);
    }

    std::stable_sort(out.begin(), out.end(), [](const GameEntry& a, const GameEntry& b) {
        return a.favorite && !b.favorite;
    });
    return out;
}

InstalledInventory scanInstalledInventory(const std::vector<GameEntry>& games) {
    InstalledInventory inv;
    std::vector<NsApplicationContentMetaStatus> metaList(64);

    for (const auto& g : games) {
        u64 baseTid = g.titleId & ~0xFFFULL;
        inv.baseIds.insert(g.titleId);
        inv.baseIds.insert(baseTid);

        s32 count = 0;
        if (R_SUCCEEDED(nsListApplicationContentMetaStatus(g.titleId, 0, metaList.data(), static_cast<s32>(metaList.size()), &count))) {
            for (s32 i = 0; i < count; ++i) {
                const auto& m = metaList[i];
                if (m.meta_type == NcmContentMetaType_Application) {
                    inv.baseIds.insert(m.application_id);
                } else if (m.meta_type == NcmContentMetaType_Patch) {
                    u32 cur = inv.patchVersions[baseTid];
                    if (m.version > cur) inv.patchVersions[baseTid] = m.version;
                } else if (m.meta_type == NcmContentMetaType_AddOnContent) {
                    inv.dlcIds.insert(m.application_id);
                }
            }
        }
    }
    return inv;
}

struct NroHeaderMini {
    u32 magic;
    u32 version;
    u32 size;
    u32 flags;
};

struct AsetSection {
    u64 offset;
    u64 size;
};

struct AsetHeader {
    u32 magic;
    u32 version;
    AsetSection icon;
    AsetSection nacp;
    AsetSection romfs;
};

static bool parseNroFile(const std::string& path, HomebrewEntry& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;

    out.nroPath = path;
    size_t slash = path.find_last_of('/');
    std::string fname = (slash == std::string::npos) ? path : path.substr(slash + 1);
    if (fname.size() > 4) fname = fname.substr(0, fname.size() - 4);
    out.name = fname;
    out.category = "Homebrew";
    out.description = "Launch " + fname + " directly from your Switch.";

    if (std::fseek(f, 0x10, SEEK_SET) == 0) {
        NroHeaderMini hdr {};
        if (std::fread(&hdr, sizeof(hdr), 1, f) == 1 && hdr.magic == 0x304F524E) {
            if (std::fseek(f, hdr.size, SEEK_SET) == 0) {
                AsetHeader aset {};
                if (std::fread(&aset, sizeof(aset), 1, f) == 1 && aset.magic == 0x54455341) {
                    if (aset.nacp.size >= sizeof(NacpStruct)) {
                        auto* nacp = new NacpStruct();
                        if (std::fseek(f, hdr.size + aset.nacp.offset, SEEK_SET) == 0 &&
                            std::fread(nacp, sizeof(NacpStruct), 1, f) == 1) {
                            NacpLanguageEntry* lang = nullptr;
                            if (R_SUCCEEDED(nacpGetLanguageEntry(nacp, &lang)) && lang && lang->name[0] != '\0') {
                                out.name = lang->name;
                                out.author = lang->author;
                            }
                            if (nacp->display_version[0] != '\0') {
                                out.version = nacp->display_version;
                            }
                        }
                        delete nacp;
                    }
                    if (aset.icon.size > 0 && aset.icon.size <= 512 * 1024) {
                        out.iconJpeg.resize(aset.icon.size);
                        if (std::fseek(f, hdr.size + aset.icon.offset, SEEK_SET) == 0) {
                            if (std::fread(out.iconJpeg.data(), 1, aset.icon.size, f) != aset.icon.size) {
                                out.iconJpeg.clear();
                            }
                        }
                    }
                }
            }
        }
    }
    std::fclose(f);

    if (!out.author.empty()) {
        out.description = "Created by " + out.author + ". Ready to open from your Homebrew shelf.";
    }

    static const SDL_Color colors[] = {
        {51, 65, 85, 255}, {79, 70, 229, 255}, {15, 118, 110, 255},
        {180, 83, 9, 255}, {126, 34, 206, 255}, {3, 105, 161, 255}
    };
    size_t h = 0;
    for (char c : out.name) h = h * 31 + static_cast<unsigned char>(c);
    out.cardColor = colors[h % (sizeof(colors) / sizeof(colors[0]))];
    return true;
}

static bool endsWithNro(const std::string& s) {
    if (s.size() < 4) return false;
    std::string ext = s.substr(s.size() - 4);
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".nro";
}

std::vector<HomebrewEntry> scanHomebrewApps() {
    std::vector<HomebrewEntry> out;
    const std::string baseDir = "sdmc:/switch";
    DIR* dir = opendir(baseDir.c_str());
    if (!dir) return out;

    struct dirent* ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        std::string full = baseDir + "/" + name;

        struct stat st {};
        if (stat(full.c_str(), &st) != 0) continue;

        if (S_ISREG(st.st_mode) && endsWithNro(name)) {
            HomebrewEntry hb;
            if (parseNroFile(full, hb)) out.push_back(std::move(hb));
        } else if (S_ISDIR(st.st_mode)) {
            DIR* sub = opendir(full.c_str());
            if (!sub) continue;
            struct dirent* subEnt = nullptr;
            while ((subEnt = readdir(sub)) != nullptr) {
                std::string sname = subEnt->d_name;
                if (endsWithNro(sname)) {
                    HomebrewEntry hb;
                    if (parseNroFile(full + "/" + sname, hb)) {
                        out.push_back(std::move(hb));
                        break;
                    }
                }
            }
            closedir(sub);
        }
    }
    closedir(dir);

    std::sort(out.begin(), out.end(), [](const HomebrewEntry& a, const HomebrewEntry& b) {
        return a.name < b.name;
    });

    return out;
}

Result launchSwitchGame(u64 titleId) {
    if (titleId == 0) return MAKERESULT(Module_Libnx, LibnxError_BadInput);

#ifdef MONOLITH_QLAUNCH
    AccountUid uid {};
    accountGetPreselectedUser(&uid);
    if (!accountUidIsValid(&uid)) {
        s32 count = 0;
        accountListAllUsers(&uid, 1, &count);
    }

    AppletApplication app {};
    Result rc = appletCreateApplication(&app, titleId);
    if (R_SUCCEEDED(rc)) {
        if (accountUidIsValid(&uid)) {
            appletApplicationSetUsers(&app, &uid, 1, false);
            struct AccountPreselectedUserLaunchParam {
                u32 magic;
                u8  is_account_selected;
                u8  pad[3];
                AccountUid uid;
                u8  reserved[0x70];
            };
            static_assert(sizeof(AccountPreselectedUserLaunchParam) == 0x88, "PreselectedUser must be 0x88 bytes");
            AppletStorage st {};
            if (R_SUCCEEDED(appletCreateStorage(&st, sizeof(AccountPreselectedUserLaunchParam)))) {
                AccountPreselectedUserLaunchParam launchParam {};
                launchParam.magic = 0xC79497CA;
                launchParam.is_account_selected = 1;
                launchParam.uid = uid;
                appletStorageWrite(&st, 0, &launchParam, sizeof(launchParam));
                appletApplicationPushLaunchParameter(&app, AppletLaunchParameterKind_PreselectedUser, &st);
            }
        }
        rc = appletApplicationStart(&app);
        appletApplicationClose(&app);
    }
    return rc;
#else
    return appletRequestLaunchApplication(titleId, nullptr);
#endif
}

Result launchHomebrewNro(const std::string& nroPath) {
    if (nroPath.empty()) return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    std::string argv = "\"" + nroPath + "\"";
    return envSetNextLoad(nroPath.c_str(), argv.c_str());
}

void freeGameTextures(std::vector<GameEntry>& games) {
    for (auto& g : games) {
        if (g.cardTex)   { SDL_DestroyTexture(g.cardTex);   g.cardTex = nullptr; }
        if (g.heroTex)   { SDL_DestroyTexture(g.heroTex);   g.heroTex = nullptr; }
        if (g.boxArtTex) { SDL_DestroyTexture(g.boxArtTex); g.boxArtTex = nullptr; }
    }
}

void freeHomebrewTextures(std::vector<HomebrewEntry>& apps) {
    for (auto& h : apps) {
        if (h.tileTex) { SDL_DestroyTexture(h.tileTex); h.tileTex = nullptr; }
        if (h.heroTex) { SDL_DestroyTexture(h.heroTex); h.heroTex = nullptr; }
    }
}

void saveLastSelectedUser(AccountUid uid) {
    if (!accountUidIsValid(&uid)) return;
    mkdir("sdmc:/monolith", 0777);
    FILE* f = std::fopen("sdmc:/monolith/last_user.bin", "wb");
    if (f) {
        std::fwrite(&uid, sizeof(AccountUid), 1, f);
        std::fclose(f);
    }
}

std::vector<UserProfileEntry> scanUserProfiles(int* outDefaultIdx) {
    std::vector<UserProfileEntry> out;
    if (outDefaultIdx) *outDefaultIdx = 0;

    AccountUid uids[ACC_USER_LIST_SIZE] {};
    s32 count = 0;
    if (R_FAILED(accountListAllUsers(uids, ACC_USER_LIST_SIZE, &count)) || count <= 0) {
        return out;
    }

    AccountUid preferredUid {};
    if (FILE* f = std::fopen("sdmc:/monolith/last_user.bin", "rb")) {
        if (std::fread(&preferredUid, sizeof(AccountUid), 1, f) != 1) {
            preferredUid = {};
        }
        std::fclose(f);
    }
    if (!accountUidIsValid(&preferredUid)) {
        accountGetLastOpenedUser(&preferredUid);
    }

    for (s32 i = 0; i < count; ++i) {
        if (!accountUidIsValid(&uids[i])) continue;

        UserProfileEntry entry;
        entry.uid = uids[i];
        entry.accentColor = pickAccentForId(uids[i].uid[0] ^ uids[i].uid[1]);

        AccountProfile prof {};
        if (R_SUCCEEDED(accountGetProfile(&prof, uids[i]))) {
            AccountProfileBase base {};
            if (R_SUCCEEDED(accountProfileGet(&prof, nullptr, &base))) {
                char nickBuf[sizeof(base.nickname) + 1] {};
                std::memcpy(nickBuf, base.nickname, sizeof(base.nickname));
                entry.nickname = nickBuf;
            }

            u32 imgSize = 0;
            if (R_SUCCEEDED(accountProfileGetImageSize(&prof, &imgSize)) && imgSize > 0 && imgSize <= 512 * 1024) {
                entry.iconJpeg.resize(imgSize);
                u32 actual = 0;
                if (R_FAILED(accountProfileLoadImage(&prof, entry.iconJpeg.data(), imgSize, &actual)) || actual == 0) {
                    entry.iconJpeg.clear();
                } else if (actual < imgSize) {
                    entry.iconJpeg.resize(actual);
                }
            }
            accountProfileClose(&prof);
        }

        if (entry.nickname.empty()) {
            entry.nickname = "User " + std::to_string(out.size() + 1);
        }

        if (outDefaultIdx && accountUidIsValid(&preferredUid) &&
            uids[i].uid[0] == preferredUid.uid[0] && uids[i].uid[1] == preferredUid.uid[1]) {
            *outDefaultIdx = static_cast<int>(out.size());
        }

        out.push_back(std::move(entry));
    }

    return out;
}

void freeUserTextures(std::vector<UserProfileEntry>& users) {
    for (auto& u : users) {
        if (u.avatarTex) { SDL_DestroyTexture(u.avatarTex); u.avatarTex = nullptr; }
    }
}

} // namespace monolith
