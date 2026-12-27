#include "file_manager.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

namespace monolith {

namespace {

std::string toLowerCopy(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

bool hasExt(const std::string& name, const std::string& extLower) {
    if (name.size() < extLower.size()) return false;
    return toLowerCopy(name.substr(name.size() - extLower.size())) == extLower;
}

std::string normalizeDir(std::string p) {
    if (p.empty() || p == "sdmc:" || p == "/") return "sdmc:/";
    if (p.rfind("sdmc:/", 0) != 0) p = "sdmc:/" + p;
    while (p.size() > 6 && p.back() == '/') p.pop_back();
    return p;
}

std::string joinPath(const std::string& dir, const std::string& name) {
    std::string d = normalizeDir(dir);
    if (d.back() == '/') return d + name;
    return d + "/" + name;
}

std::string baseNameOf(const std::string& path) {
    std::string p = path;
    while (p.size() > 6 && p.back() == '/') p.pop_back();
    size_t pos = p.find_last_of('/');
    if (pos == std::string::npos) return p;
    return p.substr(pos + 1);
}

bool copySingleFile(const std::string& src, const std::string& dst, std::string& outErr) {
    FILE* in = std::fopen(src.c_str(), "rb");
    if (!in) { outErr = "Cannot open source file"; return false; }
    FILE* out = std::fopen(dst.c_str(), "wb");
    if (!out) { std::fclose(in); outErr = "Cannot create destination file"; return false; }

    std::vector<u8> buf(256 * 1024);
    bool ok = true;
    while (true) {
        size_t n = std::fread(buf.data(), 1, buf.size(), in);
        if (n == 0) break;
        if (std::fwrite(buf.data(), 1, n, out) != n) {
            ok = false;
            outErr = "Write error (SD card full?)";
            break;
        }
    }
    std::fclose(out);
    std::fclose(in);
    if (!ok) std::remove(dst.c_str());
    return ok;
}

bool copyRecursiveInternal(const std::string& src, const std::string& dst, std::string& outErr) {
    struct stat st {};
    if (stat(src.c_str(), &st) != 0) {
        outErr = "Source not found";
        return false;
    }
    if (!S_ISDIR(st.st_mode)) {
        return copySingleFile(src, dst, outErr);
    }

    // Prevent copying a folder into itself
    if (dst == src || (dst.size() > src.size() && dst.compare(0, src.size(), src) == 0 && dst[src.size()] == '/')) {
        outErr = "Cannot copy a folder into itself";
        return false;
    }

    mkdir(dst.c_str(), 0777);
    DIR* dir = opendir(src.c_str());
    if (!dir) { outErr = "Failed to read source folder"; return false; }

    struct dirent* ent = nullptr;
    bool ok = true;
    while ((ent = readdir(dir)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        if (!copyRecursiveInternal(joinPath(src, name), joinPath(dst, name), outErr)) {
            ok = false;
            break;
        }
    }
    closedir(dir);
    return ok;
}

} // namespace

std::string parentSdPath(const std::string& dirPath) {
    std::string p = normalizeDir(dirPath);
    if (p == "sdmc:/") return "sdmc:/";
    size_t pos = p.find_last_of('/');
    if (pos == std::string::npos || pos <= 5) return "sdmc:/";
    return p.substr(0, pos);
}

std::vector<FileEntry> listSdDirectory(const std::string& dirPath) {
    std::vector<FileEntry> out;
    std::string norm = normalizeDir(dirPath);

    if (norm != "sdmc:/") {
        FileEntry up {};
        up.name = "..";
        up.fullPath = parentSdPath(norm);
        up.isDir = true;
        out.push_back(std::move(up));
    }

    DIR* dir = opendir(norm.c_str());
    if (!dir) return out;

    std::vector<FileEntry> items;
    struct dirent* ent = nullptr;
    while ((ent = readdir(dir)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;

        std::string full = joinPath(norm, name);
        struct stat st {};
        if (stat(full.c_str(), &st) != 0) continue;

        FileEntry fe {};
        fe.name = name;
        fe.fullPath = full;
        fe.isDir = S_ISDIR(st.st_mode);
        fe.sizeBytes = fe.isDir ? 0 : static_cast<u64>(st.st_size);
        items.push_back(std::move(fe));
    }
    closedir(dir);

    std::sort(items.begin(), items.end(), [](const FileEntry& a, const FileEntry& b) {
        if (a.isDir != b.isDir) return a.isDir > b.isDir;
        return toLowerCopy(a.name) < toLowerCopy(b.name);
    });

    out.insert(out.end(), std::make_move_iterator(items.begin()), std::make_move_iterator(items.end()));
    return out;
}

bool deleteSdPathRecursive(const std::string& path) {
    std::string p = normalizeDir(path);
    if (p == "sdmc:/" || p.size() <= 6) return false; // Protect SD root!

    struct stat st {};
    if (stat(p.c_str(), &st) != 0) return false;

    if (!S_ISDIR(st.st_mode)) {
        return std::remove(p.c_str()) == 0;
    }

    DIR* dir = opendir(p.c_str());
    if (!dir) return false;

    struct dirent* ent = nullptr;
    bool ok = true;
    while ((ent = readdir(dir)) != nullptr) {
        std::string name = ent->d_name;
        if (name == "." || name == "..") continue;
        if (!deleteSdPathRecursive(joinPath(p, name))) ok = false;
    }
    closedir(dir);
    return (rmdir(p.c_str()) == 0) && ok;
}

bool copySdPathRecursive(const std::string& srcPath, const std::string& dstDir, std::string& outErr) {
    std::string src = normalizeDir(srcPath);
    std::string base = baseNameOf(src);
    if (base.empty()) { outErr = "Invalid source"; return false; }

    std::string dst = joinPath(dstDir, base);
    if (dst == src) {
        // Copying into same directory: append "_copy"
        dst = joinPath(dstDir, base + "_copy");
    }
    return copyRecursiveInternal(src, dst, outErr);
}

bool moveSdPath(const std::string& srcPath, const std::string& dstDir, std::string& outErr) {
    std::string src = normalizeDir(srcPath);
    std::string base = baseNameOf(src);
    if (base.empty()) { outErr = "Invalid source"; return false; }

    std::string dst = joinPath(dstDir, base);
    if (dst == src) return true;
    if (dst.size() > src.size() && dst.compare(0, src.size(), src) == 0 && dst[src.size()] == '/') {
        outErr = "Cannot move a folder into itself";
        return false;
    }

    if (std::rename(src.c_str(), dst.c_str()) == 0) {
        return true;
    }
    // Fallback to copy + delete if rename fails across directories
    if (!copyRecursiveInternal(src, dst, outErr)) return false;
    deleteSdPathRecursive(src);
    return true;
}

bool createSdFolder(const std::string& parentDir, const std::string& folderName) {
    if (folderName.empty() || folderName == "." || folderName == ".." ||
        folderName.find('/') != std::string::npos || folderName.find('\\') != std::string::npos) {
        return false;
    }
    std::string target = joinPath(parentDir, folderName);
    return mkdir(target.c_str(), 0777) == 0;
}

bool renameSdPath(const std::string& oldPath, const std::string& newName, std::string& outNewPath) {
    if (newName.empty() || newName == "." || newName == ".." ||
        newName.find('/') != std::string::npos || newName.find('\\') != std::string::npos) {
        return false;
    }
    std::string parent = parentSdPath(oldPath);
    outNewPath = joinPath(parent, newName);
    if (outNewPath == oldPath) return true;
    return std::rename(oldPath.c_str(), outNewPath.c_str()) == 0;
}

bool promptFileManagerText(const char* header, const char* subText, const std::string& initial, std::string& outText) {
    SwkbdConfig kbd {};
    if (R_FAILED(swkbdCreate(&kbd, 0))) return false;
    swkbdConfigMakePresetDefault(&kbd);
    swkbdConfigSetHeaderText(&kbd, header);
    swkbdConfigSetSubText(&kbd, subText);
    swkbdConfigSetInitialText(&kbd, initial.c_str());
    swkbdConfigSetOkButtonText(&kbd, "OK");
    swkbdConfigSetStringLenMax(&kbd, 128);
    swkbdConfigSetBlurBackground(&kbd, 1);

    char buf[140] {};
    Result rc = swkbdShow(&kbd, buf, sizeof(buf));
    swkbdClose(&kbd);
    if (R_FAILED(rc) || buf[0] == '\0') return false;

    outText = std::string(buf);
    return !outText.empty();
}

std::vector<std::string> readTextFileLines(const std::string& path, size_t maxBytes) {
    std::vector<std::string> lines;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return lines;

    std::string data;
    data.resize(maxBytes);
    size_t got = std::fread(&data[0], 1, maxBytes, f);
    std::fclose(f);
    data.resize(got);

    std::string cur;
    for (char ch : data) {
        if (ch == '\r') continue;
        if (ch == '\n') {
            lines.push_back(cur);
            cur.clear();
            if (lines.size() >= 600) break;
        } else if (ch == '\t') {
            cur += "  ";
        } else if (static_cast<unsigned char>(ch) >= 0x20) {
            cur.push_back(ch);
            if (cur.size() >= 110) {
                lines.push_back(cur);
                cur.clear();
                if (lines.size() >= 600) break;
            }
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

bool isInstallablePackageFile(const std::string& name) {
    return hasExt(name, ".nsp") || hasExt(name, ".nsz") || hasExt(name, ".xci") || hasExt(name, ".xcz");
}

bool isNroFile(const std::string& name) {
    return hasExt(name, ".nro");
}

bool isTextViewableFile(const std::string& name) {
    return hasExt(name, ".txt") || hasExt(name, ".log") || hasExt(name, ".json") ||
           hasExt(name, ".ini") || hasExt(name, ".cfg") || hasExt(name, ".conf") ||
           hasExt(name, ".md")  || hasExt(name, ".lst") || hasExt(name, ".xml") ||
           hasExt(name, ".csv");
}

bool isImageViewableFile(const std::string& name) {
    return hasExt(name, ".jpg") || hasExt(name, ".jpeg") || hasExt(name, ".png") ||
           hasExt(name, ".bmp") || hasExt(name, ".webp");
}

} // namespace monolith
