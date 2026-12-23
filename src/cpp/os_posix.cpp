// SPDX-License-Identifier: GPL-2.0-only
// os.hpp on Linux and the other POSIX systems: each function is the system
// call it is named after, and the comments that explain a choice came here
// with the code from util.cpp, tree.cpp, cli.cpp and codec.cpp.
#include <ftw.h>
#include "os.hpp"
#include "tree.hpp"
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace hz {
namespace os {

const bool WINDOWS = false;

void init(int *, char ***) {
    // SIGXFSZ is ignored on purpose. The signal arrives when a write
    // exceeds RLIMIT_FSIZE, and the default action kills the process —
    // gzip dies that way with status 153: no cleanup runs and a truncated
    // archive that looks valid stays behind. Ignored, the write gets
    // EFBIG, write_checked catches it, the half archive is removed and the
    // exit status is 1, nvz's convention for errors. A deliberate
    // deviation from gzip, the only one on the error path.
    signal(SIGXFSZ, SIG_IGN);
}

Stat stat(const std::string &path, bool follow) {
    struct stat st;
    Stat s;
    if ((follow ? ::stat(path.c_str(), &st) : ::lstat(path.c_str(), &st)) != 0) return s;
    s.type = S_ISLNK(st.st_mode) ? Type::Link : S_ISDIR(st.st_mode) ? Type::Dir
           : S_ISREG(st.st_mode) ? Type::File : Type::Other;
    s.mode = st.st_mode & 07777;
    s.mtime_ns = (i64)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec;
    s.size = (u64)st.st_size;
    s.links = (u64)st.st_nlink;
    return s;
}

bool list_dir(const std::string &path, std::vector<std::string> *names) {
    DIR *d = opendir(path.c_str());
    if (!d) return false;
    for (struct dirent *e; (e = readdir(d)); )
        if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) names->push_back(e->d_name);
    closedir(d);
    return true;
}

FILE *open(const std::string &path, const char *mode) { return fopen(path.c_str(), mode); }
bool make_dir(const std::string &path, u32 mode) { return mkdir(path.c_str(), (mode_t)mode) == 0 || errno == EEXIST; }
bool remove(const std::string &path) { return unlink(path.c_str()) == 0; }
bool remove_dir(const std::string &path) { return rmdir(path.c_str()) == 0; }
bool rename(const std::string &from, const std::string &to) { return ::rename(from.c_str(), to.c_str()) == 0; }
bool hard_link(const std::string &from, const std::string &to) { return link(from.c_str(), to.c_str()) == 0; }
bool make_link(const std::string &target, const std::string &path) { return symlink(target.c_str(), path.c_str()) == 0; }

bool read_link(const std::string &path, std::string *target) {
    char buf[4096];
    const ssize_t l = readlink(path.c_str(), buf, sizeof buf - 1);
    if (l < 0) return false;
    target->assign(buf, (size_t)l);
    return true;
}

std::string real_path(const std::string &path) {
    char real[4096];
    return realpath(path.c_str(), real) ? real : "";
}

std::string make_temp_dir(const std::string &prefix) {
    std::string t = prefix + "XXXXXX";
    return mkdtemp(t.data()) ? t : "";
}

std::string cwd() {
    char here[4096];
    return getcwd(here, sizeof here) ? here : "";
}
bool chdir(const std::string &path) { return ::chdir(path.c_str()) == 0; }
bool is_absolute(const std::string &path) { return !path.empty() && path[0] == '/'; }

bool is_tty(int fd) { return isatty(fd) != 0; }
int sync(FILE *f) { return fsync(fileno(f)); }
bool local_time(i64 epoch, struct tm *out) {
    const time_t t = (time_t)epoch;
    return localtime_r(&t, out) != nullptr;
}
bool match(const std::string &pattern, const std::string &name) {
    return fnmatch(pattern.c_str(), name.c_str(), 0) == 0;
}

u64 free_memory() {
    FILE *f = fopen("/proc/meminfo", "r");
    if (!f) return 2ull << 30;
    char line[256];
    unsigned long kb = 0;
    while (fgets(line, sizeof line, f))
        if (sscanf(line, "MemAvailable: %lu kB", &kb) == 1) break;
    fclose(f);
    return kb ? (u64)kb * 1024 : (2ull << 30);
}

// Not what Windows does with every letter there is, and it does not have
// to be: nothing is enforced with it here.  ASCII, and the three alphabets
// a test of the rule is written in - Latin-1, Greek, Cyrillic - where the
// capital is the small letter less 32 (less 80 for U+0450..045F).
std::string upcase(const std::string &name) {
    std::string out = name;
    for (size_t i = 0; i < out.size(); i++) {
        const u8 c = (u8)out[i];
        if (c >= 'a' && c <= 'z') { out[i] = (char)(c - 32); continue; }
        if ((c & 0xE0) != 0xC0 || i + 1 >= out.size() || ((u8)out[i + 1] & 0xC0) != 0x80) continue;
        u32 cp = ((u32)(c & 0x1F) << 6) | ((u8)out[i + 1] & 0x3F);
        if ((cp >= 0xE0 && cp <= 0xFE && cp != 0xF7) || (cp >= 0x3B1 && cp <= 0x3C9 && cp != 0x3C2)
            || (cp >= 0x430 && cp <= 0x44F)) cp -= 32;
        else if (cp >= 0x450 && cp <= 0x45F) cp -= 80;
        out[i] = (char)(0xC0 | (cp >> 6)); out[i + 1] = (char)(0x80 | (cp & 0x3F));
        i++;
    }
    return out;
}

}  // namespace os

// --- declared in hz.hpp -----------------------------------------------------
std::string temp_dir() {
    const char *t = getenv("TMPDIR");
    return (t && t[0]) ? t : "/tmp";
}

Mapped::Mapped(const std::string &path) {
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) throw Error(path + ": cannot open");
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) { close(fd); throw Error(path + ": cannot map"); }
    n = (size_t)st.st_size;
    if (n) {
        void *m = mmap(nullptr, n, PROT_READ, MAP_PRIVATE, fd, 0);
        if (m == MAP_FAILED) { close(fd); n = 0; throw Error(path + ": cannot map"); }
        p = (const u8 *)m;
    }
    close(fd);
}
Mapped::~Mapped() { if (p) munmap((void *)p, n); }
Mapped &Mapped::operator=(Mapped &&o) noexcept {
    if (this != &o) { if (p) munmap((void *)p, n); p = o.p; n = o.n; o.p = nullptr; o.n = 0; }
    return *this;
}

// A scratch tree goes the way it came: by system calls. It went through
// `rm -rf '...'` in a shell before, and an apostrophe in TMPDIR ended the
// quoting there.
void remove_tree(const std::string &path) {
    nftw(path.c_str(), [](const char *p, const struct stat *, int, struct FTW *) { return ::remove(p); },
         32, FTW_DEPTH | FTW_PHYS);
}

// --- declared in tree.hpp ---------------------------------------------------
void set_metadata(const std::string &path, u32 mode, i64 mtime_ns, bool is_link) {
    struct timespec times[2];
    times[0].tv_sec = mtime_ns / 1000000000; times[0].tv_nsec = mtime_ns % 1000000000;
    times[1] = times[0];
    if (is_link) {
        utimensat(AT_FDCWD, path.c_str(), times, AT_SYMLINK_NOFOLLOW);
        return;
    }
    if (chmod(path.c_str(), mode) != 0) { /* chmod is best effort */ }
    utimensat(AT_FDCWD, path.c_str(), times, 0);
}

}  // namespace hz
