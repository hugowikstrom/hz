#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# dist/hz-$V-windows-x64.zip: hz.exe, hz's licence, and the notices of what
# is linked into it - zlib, zstd, liblzma and Fast LZMA2 ask for theirs to
# travel with a binary.
#
#   make windows && packaging/windows/package.sh VERSION [DEPS]
#
# Deterministic, like the portable packages: fixed timestamps, sorted names.
set -euo pipefail
cd "$(dirname "$0")/../.."
V="${1:?version}"
deps="${2:-$HOME/.cache/hz-opt/win/deps}"
exe=dist/hz-windows-x64/hz.exe
[ -f "$exe" ] || { echo "no $exe: run make windows"; exit 1; }
python3 - "$V" "$deps" "$exe" <<'PY'
import sys, zipfile
v, deps, exe = sys.argv[1:]
notices = [("hz", "LICENSE"), ("Fast LZMA2", "src/fl2/LICENSE"), ("zstd", f"{deps}/zstd/LICENSE"),
           ("zlib", f"{deps}/zlib/LICENSE"), ("liblzma (XZ Utils)", f"{deps}/xz/COPYING.0BSD")]
text = ("hz.exe is hyperZip %s, licensed GPL-2.0-only (LICENSE.txt), source at\n"
        "https://github.com/hugowikstrom/hz.  Statically linked into it:\n\n" % v)
for name, path in notices[1:]:
    text += "=" * 72 + "\n" + name + "\n" + "=" * 72 + "\n" + open(path, encoding="utf-8").read().strip() + "\n\n"
readme = ("hyperZip %s for 64-bit Windows\n\n"
          "  hz.exe pack DIR ARCHIVE.hz      hz.exe unpack ARCHIVE.hz DIR\n"
          "  hz.exe cf a.hz dir1 dir2        hz.exe xf a.hz        hz.exe tf a.hz\n"
          "  hz.exe --help\n\n"
          "One file, nothing to install: put hz.exe somewhere on PATH.\n"
          "Archives are the same format as on Linux and macOS.\n" % v)
out = f"dist/hz-{v}-windows-x64.zip"
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for name, data in sorted([("hz.exe", open(exe, "rb").read()), ("LICENSE.txt", open("LICENSE", "rb").read()),
                              ("NOTICES.txt", text.encode()), ("README.txt", readme.encode())]):
        info = zipfile.ZipInfo(name, (2026, 12, 20, 0, 0, 0))
        info.compress_type = zipfile.ZIP_DEFLATED
        info.external_attr = (0o755 if name.endswith(".exe") else 0o644) << 16
        z.writestr(info, data)
print(out)
PY
