// A plugin's files as one value: read out of a forge's tarball, hashed, written
// to and read back from the plugin store. The tarball is untrusted bytes from
// the network, so everything that could write outside the plugin's directory
// — `..`, absolute paths, links, devices — is refused here, at the one seam.
#ifndef ULSP_ENGINE_INSTALL_PLUGIN_TREE_HPP
#define ULSP_ENGINE_INSTALL_PLUGIN_TREE_HPP

#include "engine/plugin/tree.hpp"

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::install {

using plugin::content_hash;
using plugin::max_tree_bytes;
using plugin::max_tree_files;
using plugin::read_tree;
using plugin::TreeFile;

struct PluginTree {
    /// The commit the archive was cut from: the `comment` of its pax global
    /// header, which `git archive` — and so every forge — writes. Empty when
    /// the archive has none.
    std::string commit;
    std::vector<TreeFile> files; // sorted by path, bytewise
};

/// Reads a ustar/pax archive whose entries all sit under one top-level
/// directory (`<repo>-<ref>/`), which is dropped. Throws `IntegrityError`
/// naming the entry for anything but regular files and directories, a path
/// that leaves the tree, a name some filesystem cannot keep apart from another
/// (letter case, a trailing dot or space, a Windows device name or reserved
/// character), a path over 1024 bytes or 32 directories deep, more than
/// `max_tree_files` files, or an archive that is malformed or does not end
/// with both zero blocks of its end marker.
PluginTree read_plugin_archive(std::string_view tar);

/// Writes `files` under `dir` (created). Throws `IoError` naming the file.
void write_tree(const std::filesystem::path& dir, const std::vector<TreeFile>& files);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_PLUGIN_TREE_HPP
