// A plugin's files as one value: read out of a forge's tarball, hashed, written
// to and read back from the plugin store. The tarball is untrusted bytes from
// the network, so everything that could write outside the plugin's directory
// — `..`, absolute paths, links, devices — is refused here, at the one seam.
#ifndef ULSP_ENGINE_INSTALL_PLUGIN_TREE_HPP
#define ULSP_ENGINE_INSTALL_PLUGIN_TREE_HPP

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::install {

struct TreeFile {
    std::string path; // relative, '/'-separated
    std::string bytes;
};

struct PluginTree {
    /// The commit the archive was cut from: the `comment` of its pax global
    /// header, which `git archive` — and so every forge — writes. Empty when
    /// the archive has none.
    std::string commit;
    std::vector<TreeFile> files; // sorted by path, bytewise
};

/// At most this many files, and (gzip inflated) this many bytes, per plugin.
inline constexpr std::size_t max_tree_files = 2048;
inline constexpr std::size_t max_tree_bytes = std::size_t{64} << 20U;

/// Reads a ustar/pax archive whose entries all sit under one top-level
/// directory (`<repo>-<ref>/`), which is dropped. Throws `IntegrityError`
/// naming the entry for anything but regular files and directories, a path
/// that leaves the tree, two paths that differ only by case, or a malformed
/// archive.
PluginTree read_plugin_archive(std::string_view tar);

/// `sha256:<hex>` of the listing `<sha256 of bytes>  <path>\n` over `files` in
/// path order: the `content` of a ulsp.lock entry. Independent of how the
/// forge compressed or framed the archive.
std::string content_hash(const std::vector<TreeFile>& files);

/// Writes `files` under `dir` (created). Throws `IoError` naming the file.
void write_tree(const std::filesystem::path& dir, const std::vector<TreeFile>& files);

/// The regular files under `dir`, sorted by path. Throws `IntegrityError` for a
/// link or special file: nothing `write_tree` wrote.
std::vector<TreeFile> read_tree(const std::filesystem::path& dir);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_PLUGIN_TREE_HPP
