// SPDX-License-Identifier: GPL-2.0-only
// Tree scan, content classification, and metadata restore.
#pragma once
#include "hz.hpp"

namespace hz {

// The class decides three things: which transform is attempted, which block
// the entry ends up in, and which codec that block gets. An extension is a
// guess; magic bytes are a statement.
//
// The returned strings ("text", "binar", "png", "jpeg", "opak") are archive
// format constants — see the frozen-strings list in hz.hpp.
std::string classify(const std::string &path, const u8 *head, size_t n);

// A root that is a list and not a directory of its own: what the user
// named after `hz cf a.hz`, each under its last component, and where it is.
// It was a scratch directory of symbolic links once; a Windows user may
// not make those, and a list needs nothing of the file system.
using Members = std::map<std::string, std::string>;
// Where a name of the tree is on disk: below the root, or below the member
// its first component names.
std::string tree_path(const std::string &root, const Members &top, const std::string &rel);

// Walks the tree once and produces entries in a stable order. The number of
// skipped special files (pipes, sockets, devices) is returned in *skipped*.
// top: when not empty the root is that list of things to pack, and a member
// that is a link is read as what it points at.
// exclude: shell patterns; a name is left out, with all below it, when one
// matches its last component, its path, or prefix + path.
std::vector<Entry> scan_tree(const std::string &root, size_t *skipped, const Members &top = {},
                             const std::vector<std::string> &exclude = {}, const std::string &prefix = "");

// Restores an entry's metadata on disk: permissions and mtime. Files are
// written by whoever holds the content; this only sets metadata.
void set_metadata(const std::string &path, u32 mode, i64 mtime_ns, bool is_link);

}  // namespace hz
