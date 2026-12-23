// SPDX-License-Identifier: GPL-2.0-only
// The Windows name rules: see names.hpp for what each one closes.
#include "names.hpp"
#include "os.hpp"
#include <algorithm>
#include <cstdlib>

namespace hz {
namespace {

char up(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }

// CON, PRN, AUX, NUL, COM1-9, LPT1-9, and the two console buffers.  The
// name is what stands before the first dot, less trailing spaces: Windows
// opens the device for "nul.txt" and for "NUL .txt" alike.  COM and LPT
// also take the superscript digits of Latin-1 (U+00B9, U+00B2, U+00B3).
bool device(const std::string &c) {
    size_t n = std::min(c.find('.'), c.size());
    while (n && c[n - 1] == ' ') n--;
    std::string b;
    for (size_t i = 0; i < n; i++) b += up(c[i]);
    if (b == "CON" || b == "PRN" || b == "AUX" || b == "NUL" || b == "CONIN$" || b == "CONOUT$") return true;
    if (b.compare(0, 3, "COM") && b.compare(0, 3, "LPT")) return false;
    if (b.size() == 4) return b[3] >= '1' && b[3] <= '9';
    return b.size() == 5 && (u8)b[3] == 0xC2 && ((u8)b[4] == 0xB9 || (u8)b[4] == 0xB2 || (u8)b[4] == 0xB3);
}

// Well-formed UTF-8 and nothing else: the name becomes UTF-16 on its way
// to the system, and what does not convert would become some other name.
bool utf8(const std::string &s) {
    for (size_t i = 0; i < s.size();) {
        const u8 c = (u8)s[i];
        const int more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (more < 0 || i + (size_t)more >= s.size() + (more ? 0 : 1)) return false;
        u32 cp = more == 0 ? c : c & (0x3F >> more);
        for (int k = 1; k <= more; k++) {
            if (((u8)s[i + k] & 0xC0) != 0x80) return false;
            cp = (cp << 6) | ((u8)s[i + k] & 0x3F);
        }
        static const u32 least[4] = {0, 0x80, 0x800, 0x10000};
        if (cp < least[more] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
        i += (size_t)more + 1;
    }
    return true;
}

}  // namespace

bool windows_names() {
    static const bool on = os::WINDOWS || [] {
        const char *v = getenv("HZ_WIN_NAMES");
        return v && *v && *v != '0';
    }();
    return on;
}

const char *windows_refuses(const std::string &path) {
    if (!utf8(path)) return "the name is not UTF-8";
    for (const char ch : path) {
        if (ch == '\\' || ch == ':') return "a backslash or a colon in the name, which Windows reads as a path of its own";
        if ((u8)ch < 32 || ch == '<' || ch == '>' || ch == '"' || ch == '|' || ch == '?' || ch == '*')
            return "a character Windows allows in no file name";
    }
    for (size_t a = 0; a < path.size();) {
        const size_t b = std::min(path.find('/', a), path.size());
        if (b > a) {
            if (path[b - 1] == '.' || path[b - 1] == ' ')
                return "a name ending in a dot or a space, which Windows drops";
            if (device(path.substr(a, b - a))) return "the name of a Windows device";
        }
        a = b + 1;
    }
    return nullptr;
}

bool windows_short_name(const std::string &path) {
    for (size_t i = 0; i + 1 < path.size(); i++)
        if (path[i] == '~' && path[i + 1] >= '0' && path[i + 1] <= '9') return true;
    return false;
}

std::string windows_fold(const std::string &path) { return os::upcase(path); }

}  // namespace hz
