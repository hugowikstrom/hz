// SPDX-License-Identifier: GPL-2.0-only
// What Windows makes of a file name, as rules an unpack can check.
//
// An archive's names are somebody else's bytes.  The check in unpack
// (archive.cpp) holds them below the target as Linux reads a name; Windows
// reads the same bytes differently, and each difference is a way out:
//
//   - '\' separates components too, and ':' names a drive or a stream, so
//     "..\x" climbs and "C:x" leaves;
//   - a component's trailing dots and spaces are dropped, so "x." is "x";
//   - CON, NUL, COM1 ... are devices in every directory, with any extension;
//   - case is not told apart, so "Pivot" is the link the archive called
//     "pivot", and a file "PIVOT/x" is written through it;
//   - a name may have a second, short one ("PIVOTL~1"), which is the same
//     door again.
//
// The rules are compiled everywhere and enforced on Windows.  Elsewhere
// HZ_WIN_NAMES=1 in the environment enforces them too: that is how the test
// suite reaches them, and how an archive is checked on Linux before it is
// sent to someone who will unpack it on Windows.
#pragma once
#include "hz.hpp"

namespace hz {

bool windows_names();                       // are the rules in force?
// Why Windows cannot be trusted with this path of '/'-separated components,
// or nullptr when it can.
const char *windows_refuses(const std::string &path);
// Could a component be a short name ("ABCDEF~1")?  Refused only beside
// links: it is a good name otherwise, and editors do leave such files.
bool windows_short_name(const std::string &path);
// The path as Windows compares it: two names that fold alike are one file.
std::string windows_fold(const std::string &path);

}  // namespace hz
