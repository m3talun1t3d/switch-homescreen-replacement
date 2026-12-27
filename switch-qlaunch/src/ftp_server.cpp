#include "ftp_server.hpp"

#include <arpa/inet.h>
#include <dirent.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <switch.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sstream>
#include <vector>

namespace monolith {

namespace {

constexpr size_t FTP_IO_BUF_SIZE = 256 * 1024; // 256 KB buffered I/O

std::string toUpperAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return s;
}

std::string trimCrlf(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n')) s.pop_back();
    return s;
}

std::string normalizeVirtualPath(const std::string& cwd, const std::string& rawArg) {
    std::string combined;
    if (!rawArg.empty() && rawArg[0] == '/') {
        combined = rawArg;
    } else if (rawArg.empty()) {
        combined = cwd;
    } else {
        combined = (cwd == "/") ? ("/" + rawArg) : (cwd + "/" + rawArg);
    }

    std::vector<std::string> parts;
    size_t i = 0;
    while (i < combined.size()) {
        while (i < combined.size() && (combined[i] == '/' || combined[i] == '\\')) ++i;
        size_t start = i;
        while (i < combined.size() && combined[i] != '/' && combined[i] != '\\') ++i;
        if (i > start) {
            std::string seg = combined.substr(start, i - start);
            if (seg == ".") continue;
            if (seg == "..") {
                if (!parts.empty()) parts.pop_back();
            } else {
                parts.push_back(std::move(seg));
            }
        }
    }

    if (parts.empty()) return "/";
    std::string out;
    for (const auto& p : parts) out += "/" + p;
    return out;
}

std::string toSdmcPath(const std::string& virtPath) {
    if (virtPath.empty() || virtPath == "/") return "sdmc:/";
    if (virtPath[0] == '/') return "sdmc:" + virtPath;
    return "sdmc:/" + virtPath;
}

bool sendAll(int fd, const void* data, size_t len) {
    const auto* p = static_cast<const u8*>(data);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, 0);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool sendLine(int fd, const std::string& line) {
    std::string msg = line + "\r\n";
    return sendAll(fd, msg.data(), msg.size());
}

void tuneSocket(int fd, bool isData) {
    int nodelay = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    if (isData) {
        int bufSz = 512 * 1024;
        setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &bufSz, sizeof(bufSz));
        setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &bufSz, sizeof(bufSz));
    }
}

u32 getSwitchIpv4HostOrder(int ctrlFd) {
    // Prefer Horizon OS nifmGetCurrentIpAddress (matches mtheall/ftpd!)
    u32 nifmIp = 0;
    if (R_SUCCEEDED(nifmGetCurrentIpAddress(&nifmIp)) && nifmIp != 0) {
        return ntohl(nifmIp);
    }
    struct sockaddr_in localCtrl {};
    socklen_t lclen = sizeof(localCtrl);
    if (getsockname(ctrlFd, reinterpret_cast<struct sockaddr*>(&localCtrl), &lclen) == 0 &&
        localCtrl.sin_addr.s_addr != 0) {
        return ntohl(localCtrl.sin_addr.s_addr);
    }
    return 0;
}

std::string formatUnixListLine(const std::string& name, const struct stat& st) {
    bool isDir = S_ISDIR(st.st_mode);
    char perms[11];
    std::snprintf(perms, sizeof(perms), "%crw-rw-rw-", isDir ? 'd' : '-');

    static const char* MONTHS[12] = {
        "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"
    };
    std::time_t mt = st.st_mtime;
    struct tm tmBuf {};
    gmtime_r(&mt, &tmBuf);
    int mon = std::clamp(tmBuf.tm_mon, 0, 11);

    char dateStr[64];
    std::snprintf(dateStr, sizeof(dateStr), "%s %2d %02d:%02d",
                  MONTHS[mon], tmBuf.tm_mday, tmBuf.tm_hour, tmBuf.tm_min);

    char line[512];
    std::snprintf(line, sizeof(line), "%s 1 Switch Switch %12llu %s %s",
                  perms,
                  static_cast<unsigned long long>(isDir ? 0 : st.st_size),
                  dateStr,
                  name.c_str());
    return std::string(line);
}

std::string formatMlsxLine(const std::string& name, const struct stat& st) {
    bool isDir = S_ISDIR(st.st_mode);
    std::time_t mt = st.st_mtime;
    struct tm tmBuf {};
    gmtime_r(&mt, &tmBuf);
    char md[80];
    std::snprintf(md, sizeof(md), "%04d%02d%02d%02d%02d%02d",
                  tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
                  tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);

    char line[512];
    if (isDir) {
        std::snprintf(line, sizeof(line), "type=dir;modify=%s; %s", md, name.c_str());
    } else {
        std::snprintf(line, sizeof(line), "type=file;size=%llu;modify=%s; %s",
                      static_cast<unsigned long long>(st.st_size), md, name.c_str());
    }
    return std::string(line);
}

std::string stripListFlags(const std::string& arg) {
    if (arg.empty()) return "";
    if (arg[0] != '-') return arg;
    size_t sp = arg.find(' ');
    if (sp == std::string::npos) return "";
    std::string rest = arg.substr(sp + 1);
    while (!rest.empty() && rest[0] == ' ') rest.erase(rest.begin());
    return rest;
}

} // namespace

FtpServer::~FtpServer() {
    stop();
}

bool FtpServer::start(int port) {
    if (m_running.load()) return true;
    m_port = (port > 0 && port < 65536) ? port : 5000;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(static_cast<uint16_t>(m_port));

    if (bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) < 0) {
        close(fd);
        return false;
    }
    if (listen(fd, 4) < 0) {
        close(fd);
        return false;
    }

    m_listenFd = fd;
    m_running.store(true);
    m_thread = std::thread(&FtpServer::serverLoop, this);
    return true;
}

void FtpServer::stop() {
    if (!m_running.load()) return;
    m_running.store(false);

    if (m_listenFd >= 0) {
        shutdown(m_listenFd, SHUT_RDWR);
        close(m_listenFd);
        m_listenFd = -1;
    }
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

void FtpServer::serverLoop() {
    // Single-threaded clean accept + client loop (zero detached threads, zero TLS/handle leaks on Switch!)
    while (m_running.load()) {
        if (m_listenFd < 0) break;
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(m_listenFd, &rfds);
        struct timeval tv { 0, 200000 }; // 200 ms poll
        int sel = select(m_listenFd + 1, &rfds, nullptr, nullptr, &tv);
        if (sel <= 0) continue;

        struct sockaddr_in cli {};
        socklen_t clilen = sizeof(cli);
        int cfd = accept(m_listenFd, reinterpret_cast<struct sockaddr*>(&cli), &clilen);
        if (cfd < 0) continue;

        if (!m_running.load()) {
            close(cfd);
            break;
        }

        tuneSocket(cfd, false);
        handleClient(cfd);
        close(cfd);
    }
}

void FtpServer::handleClient(int ctrlFd) {
    sendLine(ctrlFd, "220 Monolith NX FTP Server Ready");

    std::string cwd = "/";
    std::string rnfrPath;
    u64 restOffset = 0;

    int pasvListenFd = -1;
    bool hasActivePort = false;
    struct sockaddr_in activeAddr {};
    u16 nextPasvPort = static_cast<u16>(m_port + 1);

    auto closePasv = [&]() {
        if (pasvListenFd >= 0) {
            close(pasvListenFd);
            pasvListenFd = -1;
        }
    };

    auto openDataConn = [&]() -> int {
        if (pasvListenFd >= 0) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(pasvListenFd, &rfds);
            struct timeval tv { 10, 0 };
            int sel = select(pasvListenFd + 1, &rfds, nullptr, nullptr, &tv);
            if (sel <= 0) {
                closePasv();
                return -1;
            }
            struct sockaddr_in dcli {};
            socklen_t dlen = sizeof(dcli);
            int dfd = accept(pasvListenFd, reinterpret_cast<struct sockaddr*>(&dcli), &dlen);
            closePasv();
            if (dfd >= 0) tuneSocket(dfd, true);
            return dfd;
        }
        if (hasActivePort) {
            hasActivePort = false;
            int dfd = socket(AF_INET, SOCK_STREAM, 0);
            if (dfd < 0) return -1;
            tuneSocket(dfd, true);
            if (connect(dfd, reinterpret_cast<struct sockaddr*>(&activeAddr), sizeof(activeAddr)) < 0) {
                close(dfd);
                return -1;
            }
            return dfd;
        }
        return -1;
    };

    std::string rxBuf;
    char tmp[1024];
    int idleQuarters = 0; // Disconnect idle client after 90s so other clients can connect cleanly

    while (m_running.load()) {
        size_t nl = rxBuf.find('\n');
        while (nl == std::string::npos) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(ctrlFd, &rfds);
            struct timeval tv { 0, 250000 };
            int sel = select(ctrlFd + 1, &rfds, nullptr, nullptr, &tv);
            if (sel < 0) { closePasv(); return; }
            if (sel == 0) {
                if (!m_running.load()) { closePasv(); return; }
                if (++idleQuarters >= 360) { closePasv(); return; } // 90s idle timeout
                continue;
            }
            idleQuarters = 0;
            ssize_t n = recv(ctrlFd, tmp, sizeof(tmp), 0);
            if (n <= 0) { closePasv(); return; }
            rxBuf.append(tmp, static_cast<size_t>(n));
            if (rxBuf.size() > 8192) { closePasv(); return; }
            nl = rxBuf.find('\n');
        }

        std::string line = trimCrlf(rxBuf.substr(0, nl));
        rxBuf.erase(0, nl + 1);
        if (line.empty()) continue;

        std::string cmd, arg;
        size_t sp = line.find(' ');
        if (sp == std::string::npos) {
            cmd = toUpperAscii(line);
        } else {
            cmd = toUpperAscii(line.substr(0, sp));
            arg = line.substr(sp + 1);
        }

        if (cmd == "USER") {
            sendLine(ctrlFd, "331 Anonymous login ok, send any password.");
        } else if (cmd == "PASS") {
            sendLine(ctrlFd, "230 User logged in.");
        } else if (cmd == "SYST") {
            sendLine(ctrlFd, "215 UNIX Type: L8");
        } else if (cmd == "FEAT") {
            sendLine(ctrlFd, "211-Features:\r\n SIZE\r\n MDTM\r\n REST STREAM\r\n PASV\r\n UTF8\r\n MLST type*;size*;modify*;\r\n211 End");
        } else if (cmd == "OPTS" || cmd == "TYPE" || cmd == "MODE" || cmd == "STRU" || cmd == "NOOP" || cmd == "ALLO") {
            sendLine(ctrlFd, "200 OK");
        } else if (cmd == "QUIT") {
            sendLine(ctrlFd, "221 Goodbye.");
            break;
        } else if (cmd == "PWD" || cmd == "XPWD") {
            sendLine(ctrlFd, "257 \"" + cwd + "\" is current directory.");
        } else if (cmd == "CWD") {
            std::string target = normalizeVirtualPath(cwd, arg);
            std::string sd = toSdmcPath(target);
            struct stat st {};
            if (target == "/" || (stat(sd.c_str(), &st) == 0 && S_ISDIR(st.st_mode))) {
                cwd = target;
                sendLine(ctrlFd, "250 Directory changed to " + cwd);
            } else {
                sendLine(ctrlFd, "550 Directory not found.");
            }
        } else if (cmd == "CDUP") {
            cwd = normalizeVirtualPath(cwd, "..");
            sendLine(ctrlFd, "250 Directory changed to " + cwd);
        } else if (cmd == "REST") {
            restOffset = std::strtoull(arg.c_str(), nullptr, 10);
            sendLine(ctrlFd, "350 Restart position accepted.");
        } else if (cmd == "PASV") {
            closePasv();
            hasActivePort = false;

            u32 ipHost = getSwitchIpv4HostOrder(ctrlFd);
            if (ipHost == 0) {
                sendLine(ctrlFd, "425 Cannot determine Switch IP.");
                continue;
            }

            int dfd = socket(AF_INET, SOCK_STREAM, 0);
            if (dfd < 0) { sendLine(ctrlFd, "425 Cannot open passive socket."); continue; }
            int opt = 1;
            setsockopt(dfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

            // Bind explicit rolling port in [m_port+1 .. m_port+64] (avoids getsockname port-0 quirks on Switch BSD!)
            u16 boundPort = 0;
            for (int tries = 0; tries < 64; ++tries) {
                u16 cand = nextPasvPort++;
                if (nextPasvPort > static_cast<u16>(m_port + 64)) nextPasvPort = static_cast<u16>(m_port + 1);
                struct sockaddr_in baddr {};
                baddr.sin_family = AF_INET;
                baddr.sin_addr.s_addr = INADDR_ANY;
                baddr.sin_port = htons(cand);
                if (bind(dfd, reinterpret_cast<struct sockaddr*>(&baddr), sizeof(baddr)) == 0 && listen(dfd, 1) == 0) {
                    boundPort = cand;
                    break;
                }
            }
            if (boundPort == 0) {
                close(dfd);
                sendLine(ctrlFd, "425 Cannot bind passive socket.");
                continue;
            }

            pasvListenFd = dfd;
            char pbuf[128];
            std::snprintf(pbuf, sizeof(pbuf),
                          "227 Entering Passive Mode (%u,%u,%u,%u,%u,%u).",
                          (ipHost >> 24) & 0xFF, (ipHost >> 16) & 0xFF,
                          (ipHost >> 8) & 0xFF, ipHost & 0xFF,
                          (boundPort >> 8) & 0xFF, boundPort & 0xFF);
            sendLine(ctrlFd, pbuf);
        } else if (cmd == "PORT") {
            closePasv();
            unsigned int h1, h2, h3, h4, p1, p2;
            if (std::sscanf(arg.c_str(), "%u,%u,%u,%u,%u,%u", &h1, &h2, &h3, &h4, &p1, &p2) == 6) {
                std::memset(&activeAddr, 0, sizeof(activeAddr));
                activeAddr.sin_family = AF_INET;
                u32 ipVal = ((h1 & 0xFF) << 24) | ((h2 & 0xFF) << 16) | ((h3 & 0xFF) << 8) | (h4 & 0xFF);
                activeAddr.sin_addr.s_addr = htonl(ipVal);
                activeAddr.sin_port = htons(static_cast<u16>(((p1 & 0xFF) << 8) | (p2 & 0xFF)));
                hasActivePort = true;
                sendLine(ctrlFd, "200 PORT command successful.");
            } else {
                sendLine(ctrlFd, "501 Invalid PORT syntax.");
            }
        } else if (cmd == "SIZE") {
            std::string sd = toSdmcPath(normalizeVirtualPath(cwd, arg));
            struct stat st {};
            if (stat(sd.c_str(), &st) == 0 && !S_ISDIR(st.st_mode)) {
                char sbuf[64];
                std::snprintf(sbuf, sizeof(sbuf), "213 %llu", static_cast<unsigned long long>(st.st_size));
                sendLine(ctrlFd, sbuf);
            } else {
                sendLine(ctrlFd, "550 File not found.");
            }
        } else if (cmd == "MDTM") {
            std::string sd = toSdmcPath(normalizeVirtualPath(cwd, arg));
            struct stat st {};
            if (stat(sd.c_str(), &st) == 0) {
                std::time_t mt = st.st_mtime;
                struct tm tmBuf {};
                gmtime_r(&mt, &tmBuf);
                char mbuf[80];
                std::snprintf(mbuf, sizeof(mbuf), "213 %04d%02d%02d%02d%02d%02d",
                              tmBuf.tm_year + 1900, tmBuf.tm_mon + 1, tmBuf.tm_mday,
                              tmBuf.tm_hour, tmBuf.tm_min, tmBuf.tm_sec);
                sendLine(ctrlFd, mbuf);
            } else {
                sendLine(ctrlFd, "550 File not found.");
            }
        } else if (cmd == "MLST") {
            std::string virt = normalizeVirtualPath(cwd, arg);
            std::string sd = toSdmcPath(virt);
            struct stat st {};
            if (stat(sd.c_str(), &st) == 0) {
                sendLine(ctrlFd, "250-Listing " + virt + "\r\n " + formatMlsxLine(virt, st) + "\r\n250 End");
            } else {
                sendLine(ctrlFd, "550 File not found.");
            }
        } else if (cmd == "LIST" || cmd == "NLST" || cmd == "MLSD") {
            std::string cleanArg = (cmd == "MLSD") ? arg : stripListFlags(arg);
            std::string virt = normalizeVirtualPath(cwd, cleanArg);
            std::string sd = toSdmcPath(virt);

            int dfd = openDataConn();
            if (dfd < 0) {
                sendLine(ctrlFd, "425 Failed to open data connection.");
                continue;
            }
            sendLine(ctrlFd, "150 Opening data connection for directory list.");

            DIR* dir = opendir(sd.c_str());
            if (dir) {
                std::ostringstream oss;
                struct dirent* ent = nullptr;
                while ((ent = readdir(dir)) != nullptr && m_running.load()) {
                    std::string name = ent->d_name;
                    if (name == "." || name == "..") continue;
                    std::string full = (sd.back() == '/') ? (sd + name) : (sd + "/" + name);
                    struct stat st {};
                    if (stat(full.c_str(), &st) != 0) continue;

                    if (cmd == "NLST") {
                        oss << name << "\r\n";
                    } else if (cmd == "MLSD") {
                        oss << formatMlsxLine(name, st) << "\r\n";
                    } else {
                        oss << formatUnixListLine(name, st) << "\r\n";
                    }
                }
                closedir(dir);
                std::string payload = oss.str();
                if (!payload.empty()) sendAll(dfd, payload.data(), payload.size());
                close(dfd);
                sendLine(ctrlFd, "226 Transfer complete.");
            } else {
                close(dfd);
                sendLine(ctrlFd, "550 Failed to open directory.");
            }
        } else if (cmd == "RETR") {
            std::string sd = toSdmcPath(normalizeVirtualPath(cwd, arg));
            FILE* f = std::fopen(sd.c_str(), "rb");
            if (!f) {
                restOffset = 0;
                closePasv();
                sendLine(ctrlFd, "550 Failed to open file.");
                continue;
            }
            if (restOffset > 0) {
                fseeko(f, static_cast<off_t>(restOffset), SEEK_SET);
                restOffset = 0;
            }
            int dfd = openDataConn();
            if (dfd < 0) {
                std::fclose(f);
                sendLine(ctrlFd, "425 Failed to open data connection.");
                continue;
            }

            sendLine(ctrlFd, "150 Opening binary data connection.");
            m_activeTransfers.fetch_add(1);
            std::vector<u8> ioBuf(FTP_IO_BUF_SIZE);
            bool ok = true;
            while (m_running.load()) {
                size_t got = std::fread(ioBuf.data(), 1, ioBuf.size(), f);
                if (got == 0) break;
                if (!sendAll(dfd, ioBuf.data(), got)) { ok = false; break; }
            }
            m_activeTransfers.fetch_sub(1);
            std::fclose(f);
            close(dfd);
            sendLine(ctrlFd, ok ? "226 Transfer complete." : "426 Transfer aborted.");
        } else if (cmd == "STOR" || cmd == "APPE") {
            std::string sd = toSdmcPath(normalizeVirtualPath(cwd, arg));
            const char* mode = (cmd == "APPE") ? "ab" : ((restOffset > 0) ? "r+b" : "wb");
            FILE* f = std::fopen(sd.c_str(), mode);
            if (!f && restOffset > 0) f = std::fopen(sd.c_str(), "wb");
            if (!f) {
                restOffset = 0;
                closePasv();
                sendLine(ctrlFd, "550 Failed to create file.");
                continue;
            }
            if (cmd == "STOR" && restOffset > 0) {
                fseeko(f, static_cast<off_t>(restOffset), SEEK_SET);
            }
            restOffset = 0;

            int dfd = openDataConn();
            if (dfd < 0) {
                std::fclose(f);
                sendLine(ctrlFd, "425 Failed to open data connection.");
                continue;
            }

            sendLine(ctrlFd, "150 Opening binary data connection.");
            m_activeTransfers.fetch_add(1);
            std::vector<u8> ioBuf(FTP_IO_BUF_SIZE);
            bool ok = true;
            while (m_running.load()) {
                ssize_t n = recv(dfd, ioBuf.data(), ioBuf.size(), 0);
                if (n < 0) { ok = false; break; }
                if (n == 0) break;
                if (std::fwrite(ioBuf.data(), 1, static_cast<size_t>(n), f) != static_cast<size_t>(n)) {
                    ok = false;
                    break;
                }
            }
            m_activeTransfers.fetch_sub(1);
            std::fclose(f);
            close(dfd);
            sendLine(ctrlFd, ok ? "226 OK" : "451 Write error.");
        } else if (cmd == "DELE") {
            std::string sd = toSdmcPath(normalizeVirtualPath(cwd, arg));
            if (std::remove(sd.c_str()) == 0) sendLine(ctrlFd, "250 File deleted.");
            else sendLine(ctrlFd, "550 Delete failed.");
        } else if (cmd == "MKD" || cmd == "XMKD") {
            std::string virt = normalizeVirtualPath(cwd, arg);
            std::string sd = toSdmcPath(virt);
            if (mkdir(sd.c_str(), 0777) == 0) sendLine(ctrlFd, "257 \"" + virt + "\" created.");
            else sendLine(ctrlFd, "550 Create directory failed.");
        } else if (cmd == "RMD" || cmd == "XRMD") {
            std::string virt = normalizeVirtualPath(cwd, arg);
            std::string sd = toSdmcPath(virt);
            if (rmdir(sd.c_str()) == 0) sendLine(ctrlFd, "250 Directory removed.");
            else sendLine(ctrlFd, "550 Remove directory failed.");
        } else if (cmd == "RNFR") {
            std::string sd = toSdmcPath(normalizeVirtualPath(cwd, arg));
            struct stat st {};
            if (stat(sd.c_str(), &st) == 0) {
                rnfrPath = sd;
                sendLine(ctrlFd, "350 Ready for destination name.");
            } else {
                rnfrPath.clear();
                sendLine(ctrlFd, "550 Source not found.");
            }
        } else if (cmd == "RNTO") {
            if (rnfrPath.empty()) {
                sendLine(ctrlFd, "503 Send RNFR first.");
            } else {
                std::string dst = toSdmcPath(normalizeVirtualPath(cwd, arg));
                if (std::rename(rnfrPath.c_str(), dst.c_str()) == 0) {
                    sendLine(ctrlFd, "250 Rename successful.");
                } else {
                    sendLine(ctrlFd, "550 Rename failed.");
                }
                rnfrPath.clear();
            }
        } else if (cmd == "ABOR") {
            closePasv();
            sendLine(ctrlFd, "226 Abort successful.");
        } else {
            sendLine(ctrlFd, "502 Command not implemented.");
        }
    }

    closePasv();
}

} // namespace monolith
