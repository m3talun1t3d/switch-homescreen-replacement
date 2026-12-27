#include "config.hpp"

#include <cstdio>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

namespace monolith {

static std::string extractJsonString(const std::string& body, const std::string& key, const std::string& fallback) {
    std::string needle = "\"" + key + "\"";
    size_t pos = body.find(needle);
    if (pos == std::string::npos) return fallback;
    pos = body.find(':', pos + needle.size());
    if (pos == std::string::npos) return fallback;
    pos = body.find('"', pos);
    if (pos == std::string::npos) return fallback;
    size_t end = body.find('"', pos + 1);
    if (end == std::string::npos) return fallback;
    return body.substr(pos + 1, end - pos - 1);
}

static int extractJsonInt(const std::string& body, const std::string& key, int fallback) {
    std::string needle = "\"" + key + "\"";
    size_t pos = body.find(needle);
    if (pos == std::string::npos) return fallback;
    pos = body.find(':', pos + needle.size());
    if (pos == std::string::npos) return fallback;
    try {
        return std::stoi(body.substr(pos + 1));
    } catch (...) {
        return fallback;
    }
}

static bool extractJsonBool(const std::string& body, const std::string& key, bool fallback) {
    std::string needle = "\"" + key + "\"";
    size_t pos = body.find(needle);
    if (pos == std::string::npos) return fallback;
    pos = body.find(':', pos + needle.size());
    if (pos == std::string::npos) return fallback;
    while (pos + 1 < body.size() && (body[pos + 1] == ' ' || body[pos + 1] == '\t')) ++pos;
    if (body.compare(pos + 1, 4, "true") == 0) return true;
    if (body.compare(pos + 1, 5, "false") == 0) return false;
    return fallback;
}

AppConfig loadConfig() {
    mkdir(CONFIG_DIR, 0777);
    mkdir(ART_DIR, 0777);

    AppConfig cfg;
    std::ifstream f(CONFIG_PATH);
    if (!f.is_open()) {
        saveConfig(cfg);
        return cfg;
    }

    std::stringstream ss;
    ss << f.rdbuf();
    std::string body = ss.str();

    cfg.pcServerUrl = extractJsonString(body, "pcServerUrl", cfg.pcServerUrl);
    cfg.webUploadPort = extractJsonInt(body, "webUploadPort", cfg.webUploadPort);
    cfg.ftpPort = extractJsonInt(body, "ftpPort", cfg.ftpPort);
    cfg.ftpEnabled = extractJsonBool(body, "ftpEnabled", false);
    std::string target = extractJsonString(body, "installTarget", "sd");
    cfg.installToNand = (target == "nand");
    cfg.sfxEnabled = extractJsonBool(body, "sfxEnabled", true);
    cfg.bgmEnabled = extractJsonBool(body, "bgmEnabled", true);
    cfg.showHomebrew = extractJsonBool(body, "showHomebrew", true);

    // Parse "favorites": ["0100...", ...]
    size_t favPos = body.find("\"favorites\"");
    if (favPos != std::string::npos) {
        size_t lb = body.find('[', favPos);
        size_t rb = body.find(']', lb);
        if (lb != std::string::npos && rb != std::string::npos && rb > lb) {
            std::string arr = body.substr(lb + 1, rb - lb - 1);
            size_t cur = 0;
            while (cur < arr.size()) {
                size_t q1 = arr.find('"', cur);
                if (q1 == std::string::npos) break;
                size_t q2 = arr.find('"', q1 + 1);
                if (q2 == std::string::npos) break;
                cfg.favorites.insert(arr.substr(q1 + 1, q2 - q1 - 1));
                cur = q2 + 1;
            }
        }
    }
    return cfg;
}

bool saveConfig(const AppConfig& cfg) {
    mkdir(CONFIG_DIR, 0777);
    std::ofstream f(CONFIG_PATH, std::ios::trunc);
    if (!f.is_open()) return false;

    f << "{\n";
    f << "  \"pcServerUrl\": \"" << cfg.pcServerUrl << "\",\n";
    f << "  \"webUploadPort\": " << cfg.webUploadPort << ",\n";
    f << "  \"ftpPort\": " << cfg.ftpPort << ",\n";
    f << "  \"ftpEnabled\": " << (cfg.ftpEnabled ? "true" : "false") << ",\n";
    f << "  \"installTarget\": \"" << (cfg.installToNand ? "nand" : "sd") << "\",\n";
    f << "  \"sfxEnabled\": " << (cfg.sfxEnabled ? "true" : "false") << ",\n";
    f << "  \"bgmEnabled\": " << (cfg.bgmEnabled ? "true" : "false") << ",\n";
    f << "  \"showHomebrew\": " << (cfg.showHomebrew ? "true" : "false") << ",\n";
    f << "  \"favorites\": [";
    bool first = true;
    for (const auto& tid : cfg.favorites) {
        if (!first) f << ", ";
        f << "\"" << tid << "\"";
        first = false;
    }
    f << "]\n}\n";
    return true;
}

} // namespace monolith
