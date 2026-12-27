#pragma once

#include <switch.h>
#include <cstdint>
#include <string>
#include <vector>

namespace monolith {

struct FileEntry {
    std::string name;
    std::string fullPath; // e.g. "sdmc:/switch/daybreak.nro"
    bool isDir = false;
    u64 sizeBytes = 0;
};

// Lists entries in an sdmc:/ directory (folders first, then alphabetical; includes ".." when not at root)
std::vector<FileEntry> listSdDirectory(const std::string& dirPath);

// Parent path helper ("sdmc:/a/b" -> "sdmc:/a", "sdmc:/a" -> "sdmc:/")
std::string parentSdPath(const std::string& dirPath);

// File & folder operations
bool deleteSdPathRecursive(const std::string& path);
bool copySdPathRecursive(const std::string& srcPath, const std::string& dstDir, std::string& outErr);
bool moveSdPath(const std::string& srcPath, const std::string& dstDir, std::string& outErr);
bool createSdFolder(const std::string& parentDir, const std::string& folderName);
bool renameSdPath(const std::string& oldPath, const std::string& newName, std::string& outNewPath);

// Native Switch keyboard helper for New Folder / Rename prompts
bool promptFileManagerText(const char* header, const char* subText, const std::string& initial, std::string& outText);

// Reads up to maxBytes of a text/log file into wrapped/split lines for the built-in viewer
std::vector<std::string> readTextFileLines(const std::string& path, size_t maxBytes = 131072);

// Extension classification helpers
bool isInstallablePackageFile(const std::string& name);
bool isNroFile(const std::string& name);
bool isTextViewableFile(const std::string& name);
bool isImageViewableFile(const std::string& name);

} // namespace monolith
