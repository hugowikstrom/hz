// SPDX-License-Identifier: GPL-2.0-only
// The operating system, as much of it as hz asks for.
//
// Everything that is spelled differently on Linux and on Windows is behind
// these functions: os_posix.cpp is one answer, os_win.cpp the other, and
// the Makefile compiles one of them.  The rest of hz includes no system
// header for files, directories or processes.
//
// A path here is UTF-8 with '/' between its components, on both systems:
// that is what an archive stores, and what the callers cut names with.
// os_win.cpp turns it into what Win32 wants on the way in and back on the
// way out, so a name that is not ASCII survives.
//
// Also implemented by the two files, and declared where they always were:
// Mapped, remove_tree and temp_dir (hz.hpp), set_metadata (tree.hpp), and
// on Windows run_self and run_program (worker.hpp).
#pragma once
#include "hz.hpp"
#include <ctime>

namespace hz {
namespace os {

// Once, first thing in main.  POSIX: the signal that must not kill a
// packer.  Windows: argv as UTF-8 with '/' for '\', standard in and out
// in binary - an archive goes through them - and a console that shows
// UTF-8.
void init(int *argc, char ***argv);

enum class Type { None, File, Dir, Link, Other };
struct Stat {
    Type type = Type::None;     // None = not there
    u32 mode = 0;               // permission bits; Windows has none: 0755 or 0644
    i64 mtime_ns = 0;
    u64 size = 0;
    u64 links = 1;              // names the file has
    explicit operator bool() const { return type != Type::None; }
};
// What a name is.  A link is reported as a link unless `follow` asks for
// what it points at.
Stat stat(const std::string &path, bool follow = false);

// The names in a directory, without "." and "..", in no order.
bool list_dir(const std::string &path, std::vector<std::string> *names);

FILE *open(const std::string &path, const char *mode);          // fopen
bool make_dir(const std::string &path, u32 mode);               // true also when it was there
bool remove(const std::string &path);                           // a file or a link
bool remove_dir(const std::string &path);                       // an empty directory
bool rename(const std::string &from, const std::string &to);    // over what is there
bool hard_link(const std::string &from, const std::string &to);
// A symbolic link; never followed by hz itself.  False when it could not be
// made - on Windows that is the ordinary case for a user without the
// privilege, and the caller decides what a missing link is worth.
bool make_link(const std::string &target, const std::string &path);
bool read_link(const std::string &path, std::string *target);
std::string real_path(const std::string &path);                 // absolute, links resolved; "" = not there
std::string make_temp_dir(const std::string &prefix);           // prefix + six letters; "" = failed
std::string cwd();
bool chdir(const std::string &path);
bool is_absolute(const std::string &path);

bool is_tty(int fd);
int sync(FILE *f);                    // fsync; 0, or -1 with errno set
bool local_time(i64 epoch, struct tm *out);
// A shell pattern against a name, as fnmatch(3) with no flags.
bool match(const std::string &pattern, const std::string &name);
u64 free_memory();                    // bytes available without swapping; a guess of 2 GiB if unknown

// For the Windows name rules (names.hpp): the name as the file system
// compares it, which is without regard to case.  The Windows build asks
// the system; elsewhere it is an approximation good for testing the rules.
std::string upcase(const std::string &name);
extern const bool WINDOWS;

}  // namespace os
}  // namespace hz
