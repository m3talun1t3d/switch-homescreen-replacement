#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

// Mirrors the O(1) monotonic section lookup used by NczStreamDecoder for large BKTR updates
struct Section {
    uint64_t offset;
    uint64_t size;
    uint64_t cryptoType;
};

int findSectionMonotonic(const std::vector<Section>& secs, size_t& cursor, uint64_t off, uint64_t& nextStart) {
    while (cursor < secs.size() && off >= secs[cursor].offset + secs[cursor].size) {
        cursor++;
    }
    nextStart = UINT64_MAX;
    if (cursor < secs.size()) {
        if (off >= secs[cursor].offset && off < secs[cursor].offset + secs[cursor].size) {
            return static_cast<int>(cursor);
        }
        nextStart = secs[cursor].offset;
    }
    return -1;
}

std::string decodeJsonUnicode(const std::string& raw) {
    std::string out;
    size_t i = 0;
    while (i < raw.size()) {
        char c = raw[i++];
        if (c == '\\' && i < raw.size()) {
            char esc = raw[i++];
            if (esc == 'u' && i + 4 <= raw.size()) {
                unsigned int cp = 0;
                std::sscanf(raw.substr(i, 4).c_str(), "%4x", &cp);
                i += 4;
                if (cp == 0x2018 || cp == 0x2019) out.push_back('\'');
                else if (cp == 0x201C || cp == 0x201D) out.push_back('"');
                else if (cp == 0x2013 || cp == 0x2014) out += "-";
                else if (cp == 0x2026) out += "...";
                else if (cp == 0x2022) out += "\xE2\x80\xA2";
                else if (cp >= 0x20 && cp < 0x7F) out.push_back(static_cast<char>(cp));
                continue;
            }
            out.push_back(esc);
        } else {
            out.push_back(c);
        }
    }
    return out;
}

} // namespace

int main() {
    // 1. Verify O(1) BKTR cursor lookup across 10,000 sections + gaps
    std::vector<Section> secs;
    uint64_t pos = 0x4000;
    for (int i = 0; i < 10000; ++i) {
        secs.push_back({pos, 0x1000, 3});
        pos += (i % 5 == 0) ? 0x1400 : 0x1000; // Include periodic unencrypted gaps
    }

    size_t cursor = 0;
    uint64_t nextStart = 0;
    assert(findSectionMonotonic(secs, cursor, 0x4000, nextStart) == 0);
    assert(findSectionMonotonic(secs, cursor, 0x5000, nextStart) == -1);
    assert(nextStart == 0x5400);
    assert(findSectionMonotonic(secs, cursor, 0x5400, nextStart) == 1);
    assert(findSectionMonotonic(secs, cursor, secs.back().offset + 0x10, nextStart) == 9999);
    assert(findSectionMonotonic(secs, cursor, secs.back().offset + 0x2000, nextStart) == -1);

    // 2. Verify JSON \uXXXX escape decoding (matches lan_catalog.cpp / metadata.cpp)
    assert(decodeJsonUnicode("Link\\u2019s Awakening \\u2014 Switch") == "Link's Awakening - Switch");
    assert(decodeJsonUnicode("Action \\u2022 RPG\\u2026") == "Action \xE2\x80\xA2 RPG...");

    std::puts("C++ helper tests passed!");
    return 0;
}
