// SPDX-License-Identifier: GPL-2.0-only
// The gzip surface: flag parsing and operand handling for hz run without
// a subcommand.
//
// The surface follows gzip because existing scripts, Makefiles and habits
// speak it. Contract held by the test suite:
//
//  - `hz file` replaces the file with file.nv; the archive inherits its
//    mtime and permissions. `hz -d` restores the same bytes and removes
//    the archive. -c and -k touch nothing.
//  - A directory operand becomes one archive of the tree (source kept);
//    with -r each file is packed separately, as gzip does.
//  - Exit status separates errors (1) from warnings (2); scripts rely on
//    the distinction.
//  - A tree archive is refused on standard out.
#include "archive.hpp"
#include "tree.hpp"
#include <cerrno>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>
#include <unistd.h>
#include <dirent.h>
#include <algorithm>
#include <ctime>

namespace hz {
namespace {

struct Flags {
    bool d=false,c=false,k=false,f=false,t=false,l=false,r=false,q=false,N=false;
    int v=0;
    // Default archive suffix. .hz since 2026-11-19; .nv is the old name's
    // suffix and is accepted everywhere an archive is RECOGNIZED (unpack,
    // list, test, -r filtering), so existing archives keep working. -S
    // overrides the suffix that is WRITTEN, as in gzip.
    std::string suffix = ".hz";
    PackOpts opts;                   // mode defaults to "normal"
};

int err(const std::string &m) { fprintf(stderr, "hz: %s\n", m.c_str()); return 1; }
int warn(const Flags &o, const std::string &m) {
    if (!o.q) fprintf(stderr, "hz: %s\n", m.c_str());
    return 2;
}

// Level digits map onto the modes; no digit is `normal`.  ultra has no
// digit: an unpack that slow is asked for by name.
const char *level_mode(int n) { return n <= 3 ? "fast" : n <= 6 ? "normal" : "smal"; }

struct LongFlag { const char *name; char shortc; bool takes_value; };
const LongFlag LONG_FLAGS[] = {
    {"stdout",'c',false},{"to-stdout",'c',false},{"decompress",'d',false},
    {"uncompress",'d',false},{"force",'f',false},{"help",'h',false},{"keep",'k',false},
    {"list",'l',false},{"license",'L',false},{"no-name",'n',false},{"name",'N',false},
    {"quiet",'q',false},{"silent",'q',false},{"recursive",'r',false},{"suffix",'S',true},
    {"test",'t',false},{"verbose",'v',false},{"version",'V',false},
    {"fast",'1',false},{"best",'9',false},
    {"mode",'M',true},{"codec",'K',true},{"jobs",'j',true},
    {"no-dedup",'D',false},{"no-transform",'O',false},
    {"no-sort",'s',false},{"no-classing",'C',false},
    {"block-cap",'B',true},{"portable",'P',false},
    // Swedish aliases: published reports, measurement scripts and muscle
    // memory use these. Permanent; do not remove.
    {"tyst",'q',false},{"läge",'M',true},{"lage",'M',true},{"kodek",'K',true},
    {"jobb",'j',true},{"utan-dedup",'D',false},{"utan-omvandling",'O',false},
    {"utan-sortering",'s',false},{"utan-klassning",'C',false},{"blocktak",'B',true},
    {"synchronous",0,false},{"rsyncable",0,false},{"ascii",0,false},{"no-time",0,false},
};

void help_surface() {
    printf(
"usage: hz [FLAG]... [FILE]...            gzip's way\n"
"       hz cf ARCHIVE DIR...               tar's way: create\n"
"       hz xf ARCHIVE [-C TARGET] [MEMBER...]         extract\n"
"          --exclude=PATTERN with cf; -O (to standard out) and\n"
"          --strip-components=N with xf\n"
"       hz tf ARCHIVE                                 list (tvf: with details)\n"
"       ARCHIVE may be - : hz cf - dir | ssh host 'hz xf - -C /srv'\n"

"Packs and unpacks files and directory trees. With no flags each FILE is\n"
"packed and the original replaced, just like gzip. The default mode is\n"
"`normal`: slow to pack, fast to unpack. A directory becomes ONE archive of the\n"
"whole tree.\n"
"\n"
"  -c, --stdout       write to standard out, leave the files alone\n"
"  -d, --decompress   unpack\n"
"  -f, --force        overwrite targets, follow links, repack packed files\n"
"  -k, --keep         keep the file that was packed\n"
"  -l, --list         show what the archives contain\n"
"  -q, --quiet        say nothing\n"
"  -r, --recursive    descend into directories, packing each file on its own\n"
"  -S, --suffix=.SUF  archive suffix (default .hz; .nv is always read)\n"
"  -t, --test         verify the archive: unpack and compare to the register\n"
"  -v, --verbose      say what happens\n"
"  -1 .. -9           fast .. smal: -1..-3 fast, -4..-6 normal, -7..-9 smal\n"
"                     (no digit: normal)\n"
"      --mode=M       fast | normal | smal | ultra (beats -1..-9)\n"
"      --codec=C      force zstd3 | zstd19 | zstd22 | xz9e | nvcm | nvlz\n"
"      --portable     archive readable by the stdlib Python tool on any OS\n"
"      --no-dedup --no-transform -j N\n"
"\n"
"Swedish flag names (--läge, --kodek, --utan-dedup, ...) remain as aliases.\n"
"Subcommands: hz pack|unpack|list|test — see `hz pack --help`.\n");
}

// Returns 0 on ok, otherwise an exit status.
int apply(Flags &o, char shortc, const char *value) {
    switch (shortc) {
    case 'c': o.c = true; break;         case 'd': o.d = true; break;
    case 'f': o.f = true; break;         case 'k': o.k = true; break;
    case 'l': o.l = true; break;         case 't': o.t = true; break;
    case 'q': o.q = true; o.v = 0; break;
    case 'r': o.r = true; break;         case 'v': o.v++; break;
    case 'n': o.N = false; break;        case 'N': o.N = true; break;
    case 'h': help_surface(); exit(0);
    case 'V': printf("hyperZip (hz) 2.3.2 (c++)\n"); exit(0);
    case 'L': printf("hz: original code; no terms beyond the source tree's.\n"); exit(0);
    case 'S': o.suffix = value && value[0] == '.' ? value : std::string(".") + (value ? value : ""); break;
    case 'M': o.opts.mode = value ? value : ""; break;
    case 'K': o.opts.codec = canonical_codec(value ? value : ""); break;
    case 'j': o.opts.jobs = value ? atoi(value) : 0; break;
    case 'D': o.opts.dedup = false; break;
    case 'O': o.opts.transform = false; break;
    case 's': o.opts.sort = false; break;
    case 'C': o.opts.class_blocks = false; break;
    case 'B': o.opts.block_cap = value ? ((u64)atoll(value) << 20) : 0; break;
    case 'P': o.opts.portable = true; break;
    case 0: break;                       // accepted and does nothing
    default:
        if (shortc >= '1' && shortc <= '9') { o.opts.mode = level_mode(shortc - '0'); break; }
        return 1;
    }
    return 0;
}

bool is_dir(const std::string &p) {
    struct stat st;
    return lstat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
bool is_link(const std::string &p) {
    struct stat st;
    return lstat(p.c_str(), &st) == 0 && S_ISLNK(st.st_mode);
}
bool exists(const std::string &p) {
    struct stat st;
    return lstat(p.c_str(), &st) == 0;
}
bool ends_with(const std::string &s, const std::string &suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// Recognizes both the current suffix and the legacy .nv, so archives from
// the nvz era unpack without renaming.
bool archive_suffix(const Flags &o, const std::string &s) {
    return ends_with(s, o.suffix) || ends_with(s, ".nv");
}

bool may_write(const Flags &o, const std::string &target, int *status) {
    if (o.f || !exists(target)) return true;
    if (isatty(0) && isatty(2)) {
        fprintf(stderr, "hz: %s already exists; overwrite (y/n)? ", target.c_str());
        char line[16] = {0};
        if (fgets(line, sizeof line, stdin) && (line[0] == 'y' || line[0] == 'j')) return true;
        fprintf(stderr, "\tnot overwritten\n");
        *status = std::max(*status, 2);
        return false;
    }
    Flags quieter = o;
    *status = std::max(*status, warn(quieter, target + " already exists -- unchanged"));
    return false;
}

void to_stdout(const std::string &p) {
    Byte d = read_file(p);
    // `hz -c file > /dev/full` returned 0 before this check; gzip returns
    // 1. A write error to standard out is an error, not a warning.
    write_checked(stdout, d.data(), d.size(), "standard out");
    if (fflush(stdout) != 0)
        throw Error(std::string("standard out: write failed (")
                    + std::strerror(errno) + ")");
}

void ratio_line(const Flags &o, const std::string &from, u64 raw, u64 packed,
                const std::string &to, bool replaced) {
    if (o.v < 1 || o.q) return;
    double pct = raw ? (1.0 - (double)packed / raw) * 100.0 : 0.0;
    fprintf(stderr, "%s:\t%5.1f%% -- %s %s\n", from.c_str(), pct,
            replaced ? "replaced with" : "written to", to.c_str());
}

// With -r a directory is swapped for the files inside it. In that sweep
// files with the wrong suffix are skipped silently: an `hz -r` that warns
// once per already-packed file is unusable. Explicitly named files still
// get the warning.
void expand(const Flags &o, const std::vector<std::string> &files,
            bool want_archives, std::vector<std::string> &out) {
    for (const std::string &f : files) {
        if (o.r && is_dir(f) && !is_link(f)) {
            std::vector<std::string> queue = {f};
            while (!queue.empty()) {
                std::string dir = queue.front(); queue.erase(queue.begin());
                DIR *d = opendir(dir.c_str());
                if (!d) continue;
                std::vector<std::string> names;
                for (struct dirent *e; (e = readdir(d)); ) {
                    if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
                        names.push_back(e->d_name);
                }
                closedir(d);
                std::sort(names.begin(), names.end());
                for (const std::string &nm : names) {
                    std::string s = dir + "/" + nm;
                    if (is_link(s)) continue;
                    if (is_dir(s)) { queue.push_back(s); continue; }
                    if (archive_suffix(o, nm) != want_archives) continue;
                    out.push_back(s);
                }
            }
        } else {
            out.push_back(f);
        }
    }
}

u64 tree_size(const std::string &root) {
    u64 tot = 0;
    std::vector<std::string> queue = {root};
    while (!queue.empty()) {
        std::string dir = queue.front(); queue.erase(queue.begin());
        DIR *d = opendir(dir.c_str());
        if (!d) continue;
        for (struct dirent *e; (e = readdir(d)); ) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            std::string s = dir + "/" + e->d_name;
            struct stat st;
            if (lstat(s.c_str(), &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) queue.push_back(s);
            else if (S_ISREG(st.st_mode)) tot += (u64)st.st_size;
        }
        closedir(d);
    }
    return tot;
}

std::string scratch_template() { return temp_dir() + "/hz-out-XXXXXX"; }

// --- pack -------------------------------------------------------------------
int pack_operand(const Flags &o, const std::string &p) {
    if (!exists(p)) return err(p + ": does not exist");
    std::string source = p;
    if (is_link(p)) {
        if (!o.f) return warn(o, p + " is a symlink -- skipped");
        char real[4096];
        if (!realpath(p.c_str(), real)) return err(p + ": the link points nowhere");
        source = real;
    }
    if (is_dir(source)) {
        // One archive of the whole tree; the source tree is kept.
        u64 raw = o.v ? tree_size(source) : 0;
        if (o.c) {
            std::string tmpl_s = scratch_template();
            std::vector<char> tmpl(tmpl_s.begin(), tmpl_s.end()); tmpl.push_back(0);
            if (!mkdtemp(tmpl.data())) return err("could not create scratch space");
            std::string ark = std::string(tmpl.data()) + "/out.nv";
            int status = 0;
            try { pack(source, ark, o.opts); ratio_line(o, p, raw, file_size(ark), "standard out", false); to_stdout(ark); }
            catch (const std::exception &e) { status = err(e.what()); }
            unlink(ark.c_str()); rmdir(tmpl.data());
            return status;
        }
        std::string out = p + o.suffix;
        int status = 0;
        if (!may_write(o, out, &status)) return status;
        pack(source, out, o.opts);
        ratio_line(o, p, raw, file_size(out), out, false);
        return 0;
    }
    struct stat st;
    if (lstat(source.c_str(), &st) != 0 || !S_ISREG(st.st_mode))
        return warn(o, p + " is not a regular file -- skipped");
    if (st.st_nlink > 1 && !(o.f || o.k || o.c))
        return warn(o, p + strf(" has %lu other link(s) -- unchanged", (unsigned long)(st.st_nlink - 1)));
    if (archive_suffix(o, p) && !o.f)
        return warn(o, p + " already has an archive suffix -- unchanged");
    u64 raw = (u64)st.st_size;
    if (o.c) {
        std::string tmpl_s = scratch_template();
        std::vector<char> tmpl(tmpl_s.begin(), tmpl_s.end()); tmpl.push_back(0);
        if (!mkdtemp(tmpl.data())) return err("could not create scratch space");
        std::string ark = std::string(tmpl.data()) + "/out.nv";
        int status = 0;
        try { pack_file(source, ark, o.opts); ratio_line(o, p, raw, file_size(ark), "standard out", false); to_stdout(ark); }
        catch (const std::exception &e) { status = err(e.what()); }
        unlink(ark.c_str()); rmdir(tmpl.data());
        return status;
    }
    std::string out = p + o.suffix;
    int status = 0;
    if (!may_write(o, out, &status)) return status;
    pack_file(source, out, o.opts);
    // The archive inherits the file's time and permissions, like gzip.
    set_metadata(out, st.st_mode & 07777,
                 (i64)st.st_mtim.tv_sec * 1000000000 + st.st_mtim.tv_nsec, false);
    if (!o.k) unlink(p.c_str());
    ratio_line(o, p, raw, file_size(out), out, !o.k);
    return 0;
}

// --- unpack -----------------------------------------------------------------
int unpack_operand(const Flags &o, const std::string &p_in) {
    std::string p = p_in;
    struct stat st;
    if (stat(p.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        // `hz -d file` finds file.hz, and file.nv from the nvz era.
        std::string with = p + o.suffix;
        if (exists(p)) return err(p + ": does not exist");
        if (stat(with.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
            with = p + ".nv";
            if (stat(with.c_str(), &st) != 0 || !S_ISREG(st.st_mode))
                return err(p + ": does not exist");
        }
        p = with;
    }
    if (!archive_suffix(o, p) && !(o.c || o.f))
        return warn(o, p + ": unknown suffix -- skipped");
    Register reg;
    try { reg = read_register(p); }
    catch (const std::exception &e) { return err(p + ": " + e.what()); }

    if (reg.flat) {
        std::string name = archived_name(reg);
        // Target: strip the suffix; with -N use the stored name instead.
        std::string target;
        if (o.N && !name.empty())
            target = p.substr(0, p.find_last_of('/') + 1) + name;
        else if (ends_with(p, o.suffix))
            target = p.substr(0, p.size() - o.suffix.size());
        else if (ends_with(p, ".nv"))              // the nvz-era suffix
            target = p.substr(0, p.size() - 3);
        if (target.empty()) return warn(o, p + ": unknown suffix -- skipped");
        if (o.c) {
            std::string tmpl_s = scratch_template();
            std::vector<char> tmpl(tmpl_s.begin(), tmpl_s.end()); tmpl.push_back(0);
            if (!mkdtemp(tmpl.data())) return err("could not create scratch space");
            std::string tmp = std::string(tmpl.data()) + "/f";
            int status = 0;
            try { unpack_file(p, tmp, o.opts); to_stdout(tmp); }
            catch (const std::exception &e) { status = err(e.what()); }
            unlink(tmp.c_str()); rmdir(tmpl.data());
            return status;
        }
        int status = 0;
        if (!may_write(o, target, &status)) return status;
        u64 c = file_size(p);
        unpack_file(p, target, o.opts);
        ratio_line(o, p, unpacked_size(reg), c, target, !o.k);
        if (!o.k) unlink(p.c_str());
        return 0;
    }
    // A tree archive is not a byte stream and is refused on standard out
    // rather than guessed into one.
    if (o.c)
        return err(p + ": the archive holds a tree (" + reg.root +
                   "); it cannot be written to standard out");
    std::string parent = p.find('/') == std::string::npos ? "." : p.substr(0, p.find_last_of('/'));
    std::string root = parent + "/" + reg.root;
    int status = 0;
    if (reg.root == ".") {                      // members land beside the archive: each is asked about
        for (const Entry &e : reg.entries)
            if (!e.path.empty() && e.path.find('/') == std::string::npos
                && !may_write(o, parent + "/" + e.path, &status)) return status;
    } else if (!may_write(o, root, &status)) return status;
    u64 c = file_size(p);
    PackOpts po = o.opts; po.quiet = (o.v < 2);
    unpack(p, parent, po);
    ratio_line(o, p, unpacked_size(reg), c, root, !o.k);
    if (!o.k) unlink(p.c_str());
    return 0;
}

// --- list and test ----------------------------------------------------------
int list_operand(const Flags &o, const std::string &p, u64 *sc, u64 *su, int *sn) {
    Register reg;
    try { reg = read_register(p); }
    catch (const std::exception &e) { return err(p + ": " + e.what()); }
    u64 c = file_size(p), u = unpacked_size(reg);
    std::string name = archived_name(reg);
    if (name.empty()) name = reg.root + "/";
    printf("%13llu %13llu %6.1f%%  %s\n", (unsigned long long)c, (unsigned long long)u,
           (1.0 - (double)c / std::max<u64>(u, 1)) * 100.0, name.c_str());
    *sc += c; *su += u; (*sn)++;
    if (o.v) list_archive(p);
    return 0;
}

int test_operand(const Flags &o, const std::string &p) {
    // Name the actual problem for a missing operand, as gzip does.
    // Without this check verify() swallowed the "cannot open" into a
    // generic test failure.
    if (!exists(p)) return err(p + ": does not exist");
    bool ok;
    try { ok = verify(p, o.opts); }
    catch (const std::exception &e) { return err(p + ": the test could not run (" + std::string(e.what()) + ")"); }
    if (!ok) return err(p + ": THE TEST FAILED");
    if (o.v || isatty(1)) printf("%s:\tOK\n", p.c_str());
    return 0;
}

// --- standard in -> standard out ---------------------------------------------
int stream(const Flags &o) {
    if (!o.d && !o.t && !o.l && isatty(1) && !o.f)
        return err("compressed data is not written to a terminal. "
                   "Use -f if you mean it, or give a file.");
    std::string tmpl_s = temp_dir() + "/hz-stream-XXXXXX";
    std::vector<char> tmpl(tmpl_s.begin(), tmpl_s.end()); tmpl.push_back(0);
    if (!mkdtemp(tmpl.data())) return err("could not create scratch space");
    std::string d = tmpl.data();
    std::string inner = d + "/in";
    {
        FILE *u = fopen(inner.c_str(), "wb");
        if (!u) { rmdir(d.c_str()); return err("could not write to the scratch space"); }
        u8 buf[1 << 16];
        size_t r;
        while ((r = fread(buf, 1, sizeof buf, stdin)) > 0) write_checked(u, buf, r, inner);
        close_checked(u, inner, true);
    }
    int status = 0;
    try {
        if (o.d || o.t || o.l) {
            Register reg = read_register(inner);
            if (o.l) {
                u64 sc = 0, su = 0; int sn = 0;
                printf("%13s %13s  ratio  name\n", "packed", "unpacked");
                status = list_operand(o, inner, &sc, &su, &sn);
            } else if (o.t) {
                status = test_operand(o, inner);
            } else if (!reg.flat) {
                status = err("the archive holds a tree and cannot be unpacked "
                             "to standard out — give the archive as a file");
            } else {
                std::string out = d + "/out";
                unpack_file(inner, out, o.opts);
                to_stdout(out);
                unlink(out.c_str());
            }
        } else {
            std::string ark = d + "/out.nv";
            pack_file(inner, ark, o.opts, "standard-in");
            to_stdout(ark);
            unlink(ark.c_str());
        }
    } catch (const std::exception &e) {
        status = err(e.what());
    }
    unlink(inner.c_str());
    remove_tree(d);
    return status;
}

// --- the tar surface --------------------------------------------------------
// `hz cf a.hz dir`, `hz xf a.hz -C target`, `hz tf a.hz`: the three things
// people type at tar without thinking, with the archive on standard in or
// out when it is `-` or not named at all:
//
//     hz cf - dir | ssh host 'hz xf - -C /srv'
//
// An archive is not a stream - the register is written last and read
// first - so a piped archive is spooled through scratch space on its way.
// tar's z, j, J and a are accepted and mean nothing: the compression is
// what hz is, and fingers type czf.
//
// Several operands after cf are members of one archive, stored under their
// last path component and unpacked side by side; names after xf pick
// members out, as tf prints them.

// One line per entry, as tar prints them; with details when verbose.
// picks: only these members and what is under them, as xf takes them; one
// that names nothing is an error, so `hz tf a.hz x` answers whether x is there.
void tar_names(const Register &reg, bool details, FILE *to, std::vector<std::string> picks = {}) {
    for (std::string &m : picks) {
        while (m.size() > 1 && m.back() == '/') m.pop_back();
        if (m.rfind("./", 0) == 0) m = m.substr(2);
    }
    std::vector<char> hit(picks.size(), 0);
    auto picked = [&](const std::string &name) {
        bool any = picks.empty();
        for (size_t k = 0; k < picks.size(); k++) {
            const std::string &m = picks[k];
            if (name == m || (name.size() > m.size() && name.compare(0, m.size(), m) == 0 && name[m.size()] == '/'))
                { any = true; hit[k] = 1; }
        }
        return any;
    };
    struct Missing { std::vector<std::string> &p; std::vector<char> &h;
        void check() { for (size_t k = 0; k < p.size(); k++) if (!h[k]) throw Error(p[k] + ": not in the archive"); } } missing{picks, hit};
    if (reg.flat) {
        if (!picked(archived_name(reg))) missing.check();
        if (details) fprintf(to, "-rw-r--r-- %12llu  ", (unsigned long long)unpacked_size(reg));
        fprintf(to, "%s\n", archived_name(reg).c_str());
        return;
    }
    const bool bare = reg.root == ".";          // several members, no directory of the archive's own
    for (const Entry &e : reg.entries) {
        if (bare && e.path.empty()) continue;
        std::string name = bare ? e.path : e.path.empty() ? reg.root : reg.root + "/" + e.path;
        if (!picked(name)) continue;
        if (e.kind == Kind::Dir) name += "/";
        if (details) {
            char mode[11] = "----------", when[32] = "";
            mode[0] = e.kind == Kind::Dir ? 'd' : e.kind == Kind::Link ? 'l' : '-';
            for (int b = 0; b < 9; b++) if (e.mode & (0400u >> b)) mode[1 + b] = "rwx"[b % 3];
            time_t t = (time_t)(e.mtime_ns / 1000000000);
            struct tm tm;
            if (localtime_r(&t, &tm)) strftime(when, sizeof when, "%Y-%m-%d %H:%M", &tm);
            const u64 size = e.kind == Kind::File && e.obj >= 0 && (size_t)e.obj < reg.objects.size()
                           ? reg.objects[(size_t)e.obj].size : 0;
            fprintf(to, "%s %12llu %s ", mode, (unsigned long long)size, when);
        }
        if (e.kind == Kind::Link) fprintf(to, "%s -> %s\n", name.c_str(), e.target.c_str());
        else fprintf(to, "%s\n", name.c_str());
    }
    missing.check();
}

// A scratch directory that goes away with the object.
struct Scratch {
    std::string dir;
    Scratch() {
        std::string t = scratch_template();
        std::vector<char> b(t.begin(), t.end()); b.push_back(0);
        if (!mkdtemp(b.data())) throw Error("could not create scratch space");
        dir = b.data();
    }
    ~Scratch() {
        remove_tree(dir);
    }
};

}  // namespace

// Is this first argument tar's? `x` anything is, since gzip has no -x; `c`
// and `t` are when an `f` rides along, which is how tar is typed and how
// gzip is not (`-c -f` still means to standard out, forced).
bool tar_surface(const char *arg) {
    std::string a = arg;
    const bool dashed = a.size() > 1 && a[0] == '-' && a[1] != '-';
    if (dashed) a = a.substr(1);
    if (a.empty() || a.find_first_not_of("cxtvfzjJa") != std::string::npos) return false;
    const size_t ops = (size_t)std::count_if(a.begin(), a.end(), [](char ch) { return ch == 'c' || ch == 'x' || ch == 't'; });
    if (ops != 1) return false;
    const bool f = a.find('f') != std::string::npos;
    if (!dashed) return f;                       // a bare word must look like cf, xvf, tf
    return a.find('x') != std::string::npos || f;
}

int main_tar(int argc, char **argv) {
    std::string bundle = argv[1];
    if (bundle[0] == '-') bundle = bundle.substr(1);
    char op = 0;
    int verbose = 0;
    bool quiet = false;
    std::string archive = "-", into;
    std::vector<std::string> operands;
    PackOpts po;
    int i = 2;
    auto next = [&](const std::string &what) -> std::string {
        if (i >= argc) { fprintf(stderr, "hz: %s needs a value\n", what.c_str()); exit(1); }
        return argv[i++];
    };
    for (char ch : bundle) {
        if (ch == 'c' || ch == 'x' || ch == 't') op = ch;
        else if (ch == 'v') verbose++;
        else if (ch == 'f') archive = next("f");
    }
    bool only_operands = false, to_out = false;
    while (i < argc) {
        std::string a = argv[i++];
        if (only_operands || a.empty() || a[0] != '-' || a == "-") { operands.push_back(a); continue; }
        if (a == "--") only_operands = true;
        else if (a == "-C" || a == "--directory") into = next(a);
        else if (a.rfind("--directory=", 0) == 0) into = a.substr(12);
        else if (a == "-f" || a == "--file") archive = next(a);
        else if (a.rfind("--file=", 0) == 0) archive = a.substr(7);
        else if (a == "-v" || a == "--verbose") verbose++;
        else if (a == "-q" || a == "--quiet") quiet = true;
        else if (a == "--jobs") po.jobs = atoi(next(a).c_str());
        else if (a.rfind("--jobs=", 0) == 0) po.jobs = atoi(a.c_str() + 7);
        else if (a == "--mode") po.mode = next(a);
        else if (a.rfind("--mode=", 0) == 0) po.mode = a.substr(7);
        else if (a.size() == 2 && a[1] >= '1' && a[1] <= '9') po.mode = level_mode(a[1] - '0');
        else if (a == "--portable") po.portable = true;
        else if (a == "--exclude") po.exclude.push_back(next(a));
        else if (a.rfind("--exclude=", 0) == 0) po.exclude.push_back(a.substr(10));
        else if (a == "--strip-components") po.strip = atoi(next(a).c_str());
        else if (a.rfind("--strip-components=", 0) == 0) po.strip = atoi(a.c_str() + 19);
        else if (a == "-O" || a == "--to-stdout") to_out = true;
        else if (a == "-h" || a == "--help") { help_surface(); return 0; }
        else return err("unknown flag -- '" + a + "'\nTry hz --help.");
    }
    if (po.strip < 0) return err("--strip-components takes a count");
    const std::string mode = canonical_mode(po.mode);
    if (mode.empty()) return err("unknown mode " + po.mode);
    po.mode = mode;
    if (po.mode == "fast" || po.portable) po.transform = false;
    po.quiet = true;
    (void)quiet;
    const bool piped = archive == "-";

    try {
        if (op == 'c') {
            if (operands.empty()) return err("nothing to pack: hz cf ARCHIVE DIR...");
            if (piped && isatty(1))
                return err("an archive is not written to a terminal. Name it with f, or pipe it on.");
            // -C is where the operand is looked for, as in tar; the archive
            // is named from where hz was started.
            char here[4096];
            if (!piped && archive[0] != '/' && getcwd(here, sizeof here)) archive = std::string(here) + "/" + archive;
            if (!into.empty() && chdir(into.c_str()) != 0) return err(into + ": cannot go there");
            Scratch scratch;
            const std::string out = piped ? scratch.dir + "/out.hz" : archive;
            std::string source = operands[0];
            while (source.size() > 1 && source.back() == '/') source.pop_back();
            if (operands.size() == 1) {
                if (!exists(source)) return err(source + ": does not exist");
                if (is_dir(source)) pack(source, out, po); else pack_file(source, out, po);
            } else {
                // Several members: a scratch root of links to them, followed
                // by the scan, and named "." so that they unpack side by side.
                const std::string root = scratch.dir + "/members";
                if (mkdir(root.c_str(), 0700) != 0) return err("could not create scratch space");
                for (std::string m : operands) {
                    while (m.size() > 1 && m.back() == '/') m.pop_back();
                    char real[4096];
                    if (!realpath(m.c_str(), real)) return err(m + ": does not exist");
                    const std::string name = m.substr(m.find_last_of('/') + 1);
                    if (name.empty() || name == "." || name == "..") return err(m + ": name the directory itself");
                    if (symlink(real, (root + "/" + name).c_str()) != 0)
                        return err(name + ": named twice - members of one archive need different names");
                }
                po.follow_top = true; po.root_name = ".";
                pack(root, out, po);
            }
            if (verbose) tar_names(read_register(out), verbose > 1, piped ? stderr : stdout);
            if (piped) to_stdout(out);
            return 0;
        }
        Scratch scratch;
        if (piped) {                            // spool standard in
            archive = scratch.dir + "/in.hz";
            FILE *u = fopen(archive.c_str(), "wb");
            if (!u) return err("could not write to the scratch space");
            u8 buf[1 << 16];
            size_t r;
            while ((r = fread(buf, 1, sizeof buf, stdin)) > 0) write_checked(u, buf, r, archive);
            close_checked(u, archive, true);
        }
        const Register reg = read_register(archive);
        if (op == 't') { tar_names(reg, verbose > 0, stdout, operands); return 0; }
        if (to_out) {
            // -O: the picked files' bytes on standard out, in the archive's
            // order.  They are unpacked to scratch space first - what
            // leaves has then been checked against the register.
            const std::string out = scratch.dir + "/out";
            if (mkdir(out.c_str(), 0700) != 0) return err("could not create scratch space");
            PackOpts pick = po; pick.strip = 0;
            if (reg.flat) {
                for (const std::string &m : operands)
                    if (m != archived_name(reg)) return err(m + ": not in the archive");
                unpack_file(archive, out + "/" + archived_name(reg), pick);
            } else {
                pick.members = operands;
                unpack(archive, out, pick);
            }
            for (const Entry &e : reg.entries) {
                if (e.kind != Kind::File) continue;
                const std::string at = out + "/" + (reg.flat || reg.root == "." ? e.path : reg.root + "/" + e.path);
                struct stat st;
                if (lstat(at.c_str(), &st) == 0 && S_ISREG(st.st_mode)) to_stdout(at);
            }
            return 0;
        }
        const std::string target = into.empty() ? "." : into;
        if (!is_dir(target)) return err(target + ": is not a directory");
        if (reg.flat) {
            for (const std::string &m : operands)
                if (m != archived_name(reg)) return err(m + ": not in the archive");
            unpack_file(archive, target + "/" + archived_name(reg), po);
        } else {
            po.members = operands;
            unpack(archive, target, po);
        }
        if (verbose) tar_names(reg, verbose > 1, stdout, operands);
        return 0;
    } catch (const std::exception &e) {
        return err(e.what());
    }
}

int main_gzip(int argc, char **argv) {
    Flags o;
    std::vector<std::string> files;
    bool only_files = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (only_files || a == "-" || a[0] != '-') { files.push_back(a); continue; }
        if (a == "--") { only_files = true; continue; }
        if (a.size() > 1 && a[1] == '-') {
            std::string name = a.substr(2), value;
            bool has_value = false;
            size_t eq = name.find('=');
            if (eq != std::string::npos) { value = name.substr(eq + 1); name = name.substr(0, eq); has_value = true; }
            // Unambiguous abbreviations are accepted; ambiguous ones are
            // refused, so a script using a prefix cannot silently change
            // meaning when a new flag is added.
            std::vector<const LongFlag*> hits;
            for (const LongFlag &lf : LONG_FLAGS) {
                if (name == lf.name) { hits = {&lf}; break; }
                if (strncmp(lf.name, name.c_str(), name.size()) == 0) hits.push_back(&lf);
            }
            if (hits.empty()) return err("unknown flag -- '--" + name + "'\nTry hz --help.");
            if (hits.size() > 1) {
                std::string options;
                for (auto *lf : hits) options += std::string(options.empty() ? "" : ", ") + "--" + lf->name;
                return err("ambiguous flag -- '--" + name + "' (" + options + ")");
            }
            const LongFlag &lf = *hits[0];
            if (lf.takes_value && !has_value) {
                if (i + 1 >= argc) return err("--" + std::string(lf.name) + " needs a value");
                value = argv[++i];
            }
            if (apply(o, lf.shortc, lf.takes_value ? value.c_str() : nullptr))
                return err("unknown flag -- '--" + name + "'");
            continue;
        }
        for (size_t j = 1; j < a.size(); j++) {
            char ch = a[j];
            if (ch == 'S' || ch == 'j') {
                std::string value = a.substr(j + 1);
                if (value.empty()) {
                    if (i + 1 >= argc) return err(strf("-%c needs a value", ch));
                    value = argv[++i];
                }
                apply(o, ch, value.c_str());
                break;
            }
            if (apply(o, ch, nullptr))
                return err(strf("unknown flag -- '%c'\nTry hz --help.", ch));
        }
    }
    std::string mode = canonical_mode(o.opts.mode);
    if (mode.empty()) return err("unknown mode " + o.opts.mode);
    o.opts.mode = mode;
    if (o.opts.mode == "fast") o.opts.transform = false;
    o.opts.quiet = (o.v < 2);

    if (files.empty()) return stream(o);

    int status = 0;
    if (o.l) {
        u64 sc = 0, su = 0; int sn = 0;
        if (!o.q) printf("%13s %13s  ratio  name\n", "packed", "unpacked");
        std::vector<std::string> all;
        expand(o, files, true, all);
        for (const std::string &p : all) status = std::max(status, list_operand(o, p, &sc, &su, &sn));
        if (sn > 1)
            printf("%13llu %13llu %6.1f%%  (total)\n", (unsigned long long)sc,
                   (unsigned long long)su, (1.0 - (double)sc / std::max<u64>(su, 1)) * 100.0);
        return status;
    }
    if (o.t) {
        std::vector<std::string> all;
        expand(o, files, true, all);
        for (const std::string &p : all) status = std::max(status, test_operand(o, p));
        return status;
    }
    std::vector<std::string> all;
    expand(o, files, o.d, all);
    for (const std::string &p : all) {
        // One failing operand must not abort the rest. Without this catch
        // an exception out of pack_operand escaped through main and the
        // process died in std::terminate: `hz a.txt b.txt c.txt` with
        // b.txt unreadable gave SIGABRT and a core dump (exit status 134),
        // with a.txt already packed and deleted and c.txt never processed.
        // Found in Ted Lyngmo's code review of 2026-11-18. gzip's
        // contract, measured on the same case: a warning, the rest are
        // packed, exit status 1.
        int s;
        try { s = o.d ? unpack_operand(o, p) : pack_operand(o, p); }
        catch (const std::exception &e) { s = err(p + ": " + e.what()); }
        status = std::max(status, s);
    }
    return status;
}

}  // namespace hz
