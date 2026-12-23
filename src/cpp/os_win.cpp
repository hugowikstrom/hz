// SPDX-License-Identifier: GPL-2.0-only
// os.hpp on Windows.
//
// Three things are different here and the rest follows from them.
//
// Names.  hz carries a path as UTF-8 with '/'; Win32 wants UTF-16 and takes
// '\'.  wpath() is the one way in and narrow() the one way out, and no
// narrow-character API is called with a path at all - those go through the
// process code page, where a name that is not in it stops existing.
//
// Links.  A symbolic link is made only by a process that holds the
// privilege (or on a machine in developer mode), so make_link may fail
// where nothing is wrong, and the callers know.  Reading is free: a link
// in a tree is packed as a link.  A junction is neither followed nor
// stored; it counts with the special files.
//
// Processes.  There is no fork.  A worker is this program started again
// with pipes for its standard in and out, which is all run_self ever
// promised (worker.hpp).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winioctl.h>
#include <shellapi.h>
#include <fcntl.h>
#include <io.h>
#include "os.hpp"
#include "tree.hpp"
#include "worker.hpp"
#include <atomic>
#include <cerrno>
#include <cstdlib>
#include <mutex>
#include <random>
#include <thread>

namespace hz {
namespace {

std::wstring wide(const std::string &s) {
    if (s.empty()) return L"";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string narrow(const wchar_t *w, size_t len) {
    if (!len) return "";
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, (int)len, nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, (int)len, s.data(), n, nullptr, nullptr);
    return s;
}
std::string narrow(const std::wstring &w) { return narrow(w.data(), w.size()); }

std::string slashed(std::string s) {
    for (char &c : s) if (c == '\\') c = '/';
    return s;
}

// A path for Win32.  Past MAX_PATH the plain form is refused, and a tree
// of node_modules gets there; the \\?\ form has no such limit but must be
// absolute, which is why it is only made when it is needed.
std::wstring wpath(const std::string &path) {
    std::wstring w = wide(path);
    for (wchar_t &c : w) if (c == L'/') c = L'\\';
    if (w.size() < 240 || w.compare(0, 4, L"\\\\?\\") == 0) return w;
    std::wstring full(GetFullPathNameW(w.c_str(), 0, nullptr, nullptr), L'\0');
    full.resize(GetFullPathNameW(w.c_str(), (DWORD)full.size(), full.data(), nullptr));
    if (full.empty()) return w;
    return full.compare(0, 2, L"\\\\") == 0 ? L"\\\\?\\UNC" + full.substr(1) : L"\\\\?\\" + full;
}

// What CreateFile's long answers look like without their prefix.
std::string plain(std::wstring w) {
    if (w.compare(0, 8, L"\\\\?\\UNC\\") == 0) w = L"\\" + w.substr(7);
    else if (w.compare(0, 4, L"\\\\?\\") == 0 || w.compare(0, 4, L"\\??\\") == 0) w = w.substr(4);
    return slashed(narrow(w));
}

const DWORD SHARE_ALL = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

// The name itself, opened for nothing but questions: a link is not
// followed unless asked, and a directory opens like a file.
HANDLE open_name(const std::string &path, DWORD access, bool follow) {
    return CreateFileW(wpath(path).c_str(), access, SHARE_ALL, nullptr, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS | (follow ? 0 : FILE_FLAG_OPEN_REPARSE_POINT), nullptr);
}

// FILETIME counts 100 ns from 1601.
const i64 EPOCH_1601 = 116444736000000000LL;
i64 to_ns(FILETIME ft) {
    return ((i64)(((u64)ft.dwHighDateTime << 32) | ft.dwLowDateTime) - EPOCH_1601) * 100;
}

// The part of REPARSE_DATA_BUFFER a symbolic link fills in; the SDK keeps
// the declaration in the driver kit.
struct LinkData {
    ULONG tag; USHORT len, reserved;
    USHORT sub_off, sub_len, print_off, print_len;
    ULONG flags;
    WCHAR path[1];
};

bool glob(const char *p, const char *s) {
    auto step = [](const char *c) {            // one character of UTF-8
        do c++; while (((u8)*c & 0xC0) == 0x80);
        return c;
    };
    for (; *p; p++) {
        if (*p == '*') {
            while (p[1] == '*') p++;
            for (;; s++) {
                if (glob(p + 1, s)) return true;
                if (!*s) return false;
            }
        }
        if (!*s) return false;
        if (*p == '?') { s = step(s); continue; }
        if (*p == '[') {
            const char *q = p + 1;
            const bool negate = *q == '!' || *q == '^';
            if (negate) q++;
            bool in = false;
            const char *first = q;
            for (; *q && (*q != ']' || q == first); q++) {
                if (q[1] == '-' && q[2] && q[2] != ']') {
                    if ((u8)*s >= (u8)*q && (u8)*s <= (u8)q[2]) in = true;
                    q += 2;
                } else if (*q == *s) in = true;
            }
            if (*q == ']') {                    // a set; without its bracket, a '[' like any other
                if (in == negate) return false;
                p = q; s++;
                continue;
            }
        }
        if (*p != *s) return false;
        s++;
    }
    return !*s;
}

}  // namespace

namespace os {

const bool WINDOWS = true;

void init(int *argc, char ***argv) {
    // An archive on standard in or out is bytes: the C library would
    // otherwise write CR LF for every LF and end the input at a ^Z.
    _setmode(0, _O_BINARY);
    _setmode(1, _O_BINARY);
    // A worker is allowed to die on a broken stream (worker.hpp).  It is
    // not allowed to put up a dialog about it and wait for a click.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    // Names are printed as UTF-8, and the console is told so for as long
    // as hz runs.
    static const UINT was = GetConsoleOutputCP();
    if (was && was != CP_UTF8 && SetConsoleOutputCP(CP_UTF8)) atexit([] { SetConsoleOutputCP(was); });

    // The arguments again, from the command line as the system has it:
    // what main was handed went through the code page.  '\' becomes '/'
    // here, once, so the rest of hz cuts paths in one way only.
    int n = 0;
    wchar_t **w = CommandLineToArgvW(GetCommandLineW(), &n);
    if (!w || n < 1) return;
    static std::vector<std::string> text;
    static std::vector<char *> ptr;
    for (int i = 0; i < n; i++) text.push_back(slashed(narrow(w[i], wcslen(w[i]))));
    for (std::string &t : text) ptr.push_back(t.data());
    ptr.push_back(nullptr);
    LocalFree(w);
    *argc = n; *argv = ptr.data();
}

Stat stat(const std::string &path, bool follow) {
    Stat s;
    const HANDLE h = open_name(path, FILE_READ_ATTRIBUTES, follow);
    if (h == INVALID_HANDLE_VALUE) return s;
    BY_HANDLE_FILE_INFORMATION info;
    FILE_ATTRIBUTE_TAG_INFO tag{};
    if (GetFileInformationByHandle(h, &info)) {
        const bool dir = info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
        s.type = dir ? Type::Dir : GetFileType(h) == FILE_TYPE_DISK ? Type::File : Type::Other;
        // A reparse point is a symbolic link, a junction, or a file kept
        // somewhere else (a cloud placeholder), and only the tag says
        // which.  The last kind reads as the file it is.
        if (!follow && (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            && GetFileInformationByHandleEx(h, FileAttributeTagInfo, &tag, sizeof tag)) {
            if (tag.ReparseTag == IO_REPARSE_TAG_SYMLINK) s.type = Type::Link;
            else if (tag.ReparseTag == IO_REPARSE_TAG_MOUNT_POINT) s.type = Type::Other;
        }
        s.mode = dir ? 0755 : 0644;
        s.mtime_ns = to_ns(info.ftLastWriteTime);
        s.size = ((u64)info.nFileSizeHigh << 32) | info.nFileSizeLow;
        s.links = info.nNumberOfLinks;
    }
    CloseHandle(h);
    return s;
}

bool list_dir(const std::string &path, std::vector<std::string> *names) {
    std::wstring w = wpath(path);
    w += !w.empty() && w.back() == L'\\' ? L"*" : L"\\*";
    WIN32_FIND_DATAW e;
    const HANDLE h = FindFirstFileExW(w.c_str(), FindExInfoBasic, &e, FindExSearchNameMatch, nullptr,
                                      FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;   // an empty drive
    do {
        if (wcscmp(e.cFileName, L".") && wcscmp(e.cFileName, L".."))
            names->push_back(narrow(e.cFileName, wcslen(e.cFileName)));
    } while (FindNextFileW(h, &e));
    FindClose(h);
    return true;
}

// "N": the file is this process's.  The C library opens a file so that a
// child inherits it, and a worker started while an unpacked file was open
// would hold it open after the unpack had closed it.
FILE *open(const std::string &path, const char *mode) {
    return _wfopen(wpath(path).c_str(), (wide(mode) + L"N").c_str());
}

bool make_dir(const std::string &path, u32) {
    if (CreateDirectoryW(wpath(path).c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS) return true;
    return stat(path, true).type == Type::Dir;      // "C:" is there and cannot be made
}

bool remove(const std::string &path) {
    const std::wstring w = wpath(path);
    if (DeleteFileW(w.c_str())) return true;
    const DWORD a = GetFileAttributesW(w.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return false;
    // A link to a directory is a directory to DeleteFile.  Only the link
    // goes: a directory that is not a reparse point is left alone here.
    if (a & FILE_ATTRIBUTE_DIRECTORY)
        return (a & FILE_ATTRIBUTE_REPARSE_POINT) && RemoveDirectoryW(w.c_str());
    if (!(a & FILE_ATTRIBUTE_READONLY)) return false;
    SetFileAttributesW(w.c_str(), a & ~(DWORD)FILE_ATTRIBUTE_READONLY);
    return DeleteFileW(w.c_str()) != 0;
}

bool remove_dir(const std::string &path) { return RemoveDirectoryW(wpath(path).c_str()) != 0; }

bool rename(const std::string &from, const std::string &to) {
    return MoveFileExW(wpath(from).c_str(), wpath(to).c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
}

bool hard_link(const std::string &from, const std::string &to) {
    return CreateHardLinkW(wpath(to).c_str(), wpath(from).c_str(), nullptr) != 0;
}

bool make_link(const std::string &target, const std::string &path) {
    // Windows wants to be told whether the link is to a directory, and
    // only what is there now can answer: an unpack has made every
    // directory before its first link.  A target that is not there yet,
    // or never, is linked to as a file.
    const std::string from = is_absolute(target) ? target
                           : path.substr(0, path.find_last_of('/') + 1) + target;
    std::wstring t = wide(target);
    for (wchar_t &c : t) if (c == L'/') c = L'\\';
    const DWORD dir = stat(from, true).type == Type::Dir ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0;
    const DWORD unprivileged = 0x2;     // SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE: developer mode
    const std::wstring w = wpath(path);
    // Before Windows 10 1703 the flag is not known and the call is refused whole.
    if (!CreateSymbolicLinkW(w.c_str(), t.c_str(), dir | unprivileged)
        && !(GetLastError() == ERROR_INVALID_PARAMETER && CreateSymbolicLinkW(w.c_str(), t.c_str(), dir))) return false;
    // Said and done are two things: Wine 10 answers yes and makes nothing.
    return stat(path).type == Type::Link;
}

bool read_link(const std::string &path, std::string *target) {
    const HANDLE h = open_name(path, FILE_READ_ATTRIBUTES, false);
    if (h == INVALID_HANDLE_VALUE) return false;
    alignas(LinkData) char buf[MAXIMUM_REPARSE_DATA_BUFFER_SIZE];
    DWORD got = 0;
    const bool ok = DeviceIoControl(h, FSCTL_GET_REPARSE_POINT, nullptr, 0, buf, sizeof buf, &got, nullptr);
    CloseHandle(h);
    const LinkData *d = (const LinkData *)buf;
    if (!ok || d->tag != IO_REPARSE_TAG_SYMLINK) return false;
    // The print name is the target as it was given; the substitute name is
    // the same thing spelled for the kernel, and the only one always there.
    const bool print = d->print_len != 0;
    const std::wstring w((const wchar_t *)((const char *)d->path + (print ? d->print_off : d->sub_off)),
                         (print ? d->print_len : d->sub_len) / sizeof(wchar_t));
    *target = plain(w);
    return true;
}

std::string real_path(const std::string &path) {
    const HANDLE h = open_name(path, FILE_READ_ATTRIBUTES, true);
    if (h == INVALID_HANDLE_VALUE) return "";
    std::wstring w(GetFinalPathNameByHandleW(h, nullptr, 0, FILE_NAME_NORMALIZED), L'\0');
    w.resize(GetFinalPathNameByHandleW(h, w.data(), (DWORD)w.size(), FILE_NAME_NORMALIZED));
    CloseHandle(h);
    std::string real = plain(w);
    while (real.size() > 3 && real.back() == '/') real.pop_back();
    return real;
}

std::string make_temp_dir(const std::string &prefix) {
    static const char letters[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    std::random_device rd;
    for (int tries = 0; tries < 100; tries++) {
        std::string d = prefix;
        for (int i = 0; i < 6; i++) d += letters[rd() % 36];
        if (CreateDirectoryW(wpath(d).c_str(), nullptr)) return d;
        if (GetLastError() != ERROR_ALREADY_EXISTS) break;
    }
    return "";
}

std::string cwd() {
    std::wstring w(GetCurrentDirectoryW(0, nullptr), L'\0');
    w.resize(GetCurrentDirectoryW((DWORD)w.size(), w.data()));
    return slashed(narrow(w));
}
bool chdir(const std::string &path) { return SetCurrentDirectoryW(wpath(path).c_str()) != 0; }
// "C:x" is not absolute, but it is not below the current directory either.
bool is_absolute(const std::string &path) {
    return !path.empty() && (path[0] == '/' || path[0] == '\\' || (path.size() > 1 && path[1] == ':'));
}

bool is_tty(int fd) { return _isatty(fd) != 0; }

// A pipe and the console have nothing to flush to, and say so with an error.
int sync(FILE *f) {
    const HANDLE h = (HANDLE)_get_osfhandle(_fileno(f));
    if (h == INVALID_HANDLE_VALUE || GetFileType(h) != FILE_TYPE_DISK || FlushFileBuffers(h)) return 0;
    errno = EIO;
    return -1;
}

bool local_time(i64 epoch, struct tm *out) {
    const time_t t = (time_t)epoch;
    return localtime_s(out, &t) == 0;
}

bool match(const std::string &pattern, const std::string &name) {
    return glob(pattern.c_str(), name.c_str());
}

u64 free_memory() {
    MEMORYSTATUSEX m;
    m.dwLength = sizeof m;
    return GlobalMemoryStatusEx(&m) && m.ullAvailPhys ? m.ullAvailPhys : 2ull << 30;
}

// The system's own table, not ours: the point is to agree with the file
// system about which two names are one.
std::string upcase(const std::string &name) {
    const std::wstring w = wide(name);
    if (w.empty()) return "";
    std::wstring u(w.size(), L'\0');
    if (!LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, w.data(), (int)w.size(), u.data(), (int)u.size(),
                       nullptr, nullptr, 0)) {
        u = w;
        CharUpperBuffW(u.data(), (DWORD)u.size());
    }
    return narrow(u);
}

}  // namespace os

// --- declared in hz.hpp -----------------------------------------------------
// TMPDIR first, as everywhere else in hz; then where Windows keeps scratch.
std::string temp_dir() {
    std::wstring w;
    if (const wchar_t *t = _wgetenv(L"TMPDIR")) w = t;
    if (w.empty()) {
        w.assign(GetTempPathW(0, nullptr), L'\0');
        w.resize(GetTempPathW((DWORD)w.size(), w.data()));
    }
    std::string d = slashed(narrow(w));
    while (d.size() > 3 && d.back() == '/') d.pop_back();
    return d.empty() ? "." : d;
}

Mapped::Mapped(const std::string &path) {
    const HANDLE f = CreateFileW(wpath(path).c_str(), GENERIC_READ, SHARE_ALL, nullptr, OPEN_EXISTING,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) throw Error(path + ": cannot open");
    LARGE_INTEGER size;
    if (GetFileType(f) != FILE_TYPE_DISK || !GetFileSizeEx(f, &size)) { CloseHandle(f); throw Error(path + ": cannot map"); }
    n = (size_t)size.QuadPart;
    if (n) {
        // The view keeps the mapping alive and the mapping the file: both
        // handles can go at once, and only the pointer has to be kept.
        const HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr);
        p = m ? (const u8 *)MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : nullptr;
        if (m) CloseHandle(m);
        if (!p) { CloseHandle(f); n = 0; throw Error(path + ": cannot map"); }
    }
    CloseHandle(f);
}
Mapped::~Mapped() { if (p) UnmapViewOfFile(p); }
Mapped &Mapped::operator=(Mapped &&o) noexcept {
    if (this != &o) { if (p) UnmapViewOfFile(p); p = o.p; n = o.n; o.p = nullptr; o.n = 0; }
    return *this;
}

// Only what is a directory in its own right is gone into.  A link or a
// junction is removed as the name it is, and what it points at stays.
void remove_tree(const std::string &path) {
    if (os::stat(path).type != os::Type::Dir) { os::remove(path); return; }
    std::vector<std::string> names;
    os::list_dir(path, &names);
    for (const std::string &nm : names) remove_tree(path + "/" + nm);
    os::remove_dir(path);
}

// --- declared in tree.hpp ---------------------------------------------------
// The time only.  Permission bits have no place to go: what Windows has
// instead is an access list, inherited from the directory, and that is the
// right one.
void set_metadata(const std::string &path, u32, i64 mtime_ns, bool is_link) {
    const HANDLE h = open_name(path, FILE_WRITE_ATTRIBUTES, !is_link);
    if (h == INVALID_HANDLE_VALUE) return;
    const i64 t = (mtime_ns - (mtime_ns % 100 + 100) % 100) / 100 + EPOCH_1601;
    FILETIME ft;
    ft.dwLowDateTime = (DWORD)(u64)t; ft.dwHighDateTime = (DWORD)((u64)t >> 32);
    if (t > 0) SetFileTime(h, nullptr, &ft, &ft);
    CloseHandle(h);
}

// --- declared in worker.hpp -------------------------------------------------
// hzgpu is the one program hz starts that is not itself, and it is not
// built for Windows.
std::string sibling_binary(const std::string &name) { return name; }
Byte run_program(const std::string &binary, const std::vector<std::string> &, const u8 *, size_t, int *) {
    throw Error(binary + ": not part of the Windows build");
}

Byte run_self(const std::vector<std::string> &arg, const u8 *in, size_t n, int *exit_code) {
    std::wstring exe(32768, L'\0');
    exe.resize(GetModuleFileNameW(nullptr, exe.data(), (DWORD)exe.size()));
    // The arguments are words of hz's own (hzcm pack, davinci unpack, a
    // level): nothing in them needs quoting.
    std::wstring cmd = L"hz";
    for (const std::string &a : arg) cmd += L" " + wide(a);

    // A child inherits every inheritable handle there is at the moment it
    // is created, not only the three it is given.  Workers start from many
    // threads at once: were two pairs of pipes open and inheritable at the
    // same time, each child would hold the other's write end, neither
    // would see the end of its input, and both would wait forever - the
    // hang worker.cpp closes with O_CLOEXEC.  So the ends meant for the
    // child exist as inheritable handles only under this lock, from their
    // making to the child's.
    HANDLE in_r = nullptr, in_w = nullptr, out_r = nullptr, out_w = nullptr;
    PROCESS_INFORMATION pi{};
    BOOL started = FALSE;
    {
        static std::mutex one_at_a_time;
        std::lock_guard<std::mutex> lock(one_at_a_time);
        SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
        if (!CreatePipe(&in_r, &in_w, &sa, 1 << 16)) throw Error("pipe failed");
        if (!CreatePipe(&out_r, &out_w, &sa, 1 << 16)) { CloseHandle(in_r); CloseHandle(in_w); throw Error("pipe failed"); }
        SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si{};
        si.cb = sizeof si;
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = in_r; si.hStdOutput = out_w; si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        started = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi);
        CloseHandle(in_r); CloseHandle(out_w);
    }
    if (!started) { CloseHandle(in_w); CloseHandle(out_r); throw Error("could not start a worker"); }

    // The writer gets its own thread, for the reason given in worker.cpp:
    // without it both ends wait on a full pipe.
    std::thread writer([&] {
        size_t left = n;
        const u8 *p = in;
        while (left) {
            DWORD s = 0;
            if (!WriteFile(in_w, p, (DWORD)std::min<size_t>(left, 1 << 20), &s, nullptr) || !s) break;
            p += s; left -= s;
        }
        CloseHandle(in_w);
    });

    Byte out;
    u8 buf[1 << 16];
    for (;;) {
        DWORD r = 0;
        if (!ReadFile(out_r, buf, sizeof buf, &r, nullptr) || !r) break;
        out.insert(out.end(), buf, buf + r);
    }
    CloseHandle(out_r);
    writer.join();
    DWORD status = 1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    if (!GetExitCodeProcess(pi.hProcess, &status)) status = 1;
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    *exit_code = (int)status;
    return out;
}

}  // namespace hz
