// SPDX-License-Identifier: GPL-2.0-only
// Tree walking and content classification: scan a directory into Entry
// records, classify file heads, restore metadata on unpack.
#include "tree.hpp"
#include "os.hpp"
#include <cstring>
#include <algorithm>
#include <set>

namespace hz {
namespace {

const std::set<std::string> TEXT_EXTS = {
 ".txt",".md",".json",".jsonl",".js",".mjs",".cjs",".ts",".tsx",".jsx",".py",".rs",
 ".go",".c",".h",".cpp",".hpp",".java",".sh",".bash",".zsh",".sql",".css",".scss",".html",".htm",
 ".xml",".svg",".yml",".yaml",".toml",".ini",".cfg",".conf",".service",".log",".csv",".tsv",
 ".po",".pot",".map",".lock",".patch",".diff",".rst",".tex",".webmanifest"};

const std::set<std::string> OPAQUE_EXTS = {
 ".mp4",".m4a",".m4v",".mov",".mkv",".webm",".mp3",".ogg",".opus",".flac",
 ".webp",".avif",".heic",".gif",".zip",".gz",".tgz",".bz2",".xz",".zst",".7z",".rar",".br",
 ".woff",".woff2",".pdf",".jxl",".wasm",".deb",".rpm",".whl",".jar",".apk",".odt",".ods",
 ".docx",".xlsx",".pptx"};

}  // namespace

std::string classify(const std::string &path, const u8 *head, size_t n) {
    if (n >= 8 && !memcmp(head, "\x89PNG\r\n\x1a\n", 8)) return "png";
    if (n >= 3 && head[0] == 0xff && head[1] == 0xd8 && head[2] == 0xff) return "jpeg";
    std::string e = extension_of(path);
    // Model weights. A safetensors file opens with a length and a JSON
    // header, which the printable-byte test below takes for text, and a
    // multi-gigabyte tensor then lands in the text class beside the READMEs.
    if (n >= 4 && !memcmp(head, "GGUF", 4)) return "binar";
    if (e == ".gguf" || e == ".safetensors") return "binar";
    if (OPAQUE_EXTS.count(e)) return "opak";
    if (TEXT_EXTS.count(e)) return "text";
    // Unknown extension: fewer than one byte in twenty outside the
    // printable range classifies as text. Text compresses better next to
    // text.
    size_t probe = std::min<size_t>(n, 4096), odd = 0;
    for (size_t i = 0; i < probe; i++) {
        u8 b = head[i];
        if (b < 9 || (b > 13 && b < 32)) odd++;
    }
    if (probe && odd * 20 < probe) return "text";
    return "binar";
}

std::string tree_path(const std::string &root, const Members &top, const std::string &rel) {
    if (top.empty() || rel.empty()) return rel.empty() ? root : root + "/" + rel;
    const size_t cut = rel.find('/');
    const auto m = top.find(rel.substr(0, cut));
    if (m == top.end()) throw Error(rel + ": not a member");
    return cut == std::string::npos ? m->second : m->second + rel.substr(cut);
}

std::vector<Entry> scan_tree(const std::string &root, size_t *skipped, const Members &top,
                             const std::vector<std::string> &exclude, const std::string &prefix) {
    auto left_out = [&](const std::string &name, const std::string &path) {
        for (const std::string &pat : exclude)
            if (os::match(pat, name) || os::match(pat, path) || os::match(pat, prefix + path)) return true;
        return false;
    };
    std::vector<Entry> entries;
    *skipped = 0;

    // Breadth first with directories sorted: a deterministic walk order
    // gives a reproducible archive.
    std::vector<std::string> queue = {""};
    while (!queue.empty()) {
        std::string rel = queue.front();
        queue.erase(queue.begin());
        std::string full = tree_path(root, top, rel);

        // A member of a list is named by the user, and may be named through
        // a link: its mode and time are those of what it is, not the link's.
        const bool member = !top.empty() && !rel.empty() && rel.find('/') == std::string::npos;
        const os::Stat st = os::stat(full, member);
        if (!st) throw Error(full + ": cannot read");
        Entry dir; dir.path = rel; dir.kind = Kind::Dir;
        dir.mode = st.mode;
        dir.mtime_ns = st.mtime_ns;
        entries.push_back(dir);

        std::vector<std::string> names;
        if (!top.empty() && rel.empty()) for (const auto &m : top) names.push_back(m.first);
        else if (!os::list_dir(full, &names)) throw Error(full + ": cannot open");
        std::sort(names.begin(), names.end());

        std::vector<std::string> subdirs;
        for (const std::string &nm : names) {
            std::string r = rel.empty() ? nm : rel + "/" + nm;
            if (!exclude.empty() && left_out(nm, r)) continue;
            std::string f = tree_path(root, top, r);
            const os::Stat s2 = os::stat(f, !top.empty() && rel.empty());
            if (!s2) continue;
            if (s2.type == os::Type::Link) {
                // A symlink to a directory must be caught here: testing
                // for directories first drops it silently from the archive
                // — the fault the test suite found in the Python version.
                Entry p; p.path = r; p.kind = Kind::Link; p.mtime_ns = s2.mtime_ns;
                if (!os::read_link(f, &p.target)) continue;
                entries.push_back(p);
            } else if (s2.type == os::Type::Dir) {
                subdirs.push_back(r);
            } else if (s2.type == os::Type::File) {
                Entry p; p.path = r; p.kind = Kind::File; p.mode = s2.mode;
                p.mtime_ns = s2.mtime_ns; p.size = s2.size;
                entries.push_back(p);
            } else {
                (*skipped)++;      // pipes, sockets, devices
            }
        }
        queue.insert(queue.begin(), subdirs.begin(), subdirs.end());
    }
    return entries;
}

}  // namespace hz
