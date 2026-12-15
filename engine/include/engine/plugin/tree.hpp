// A plugin's files as one value, and the hash that pins them: what
// `ulsp plugin install` computes over a fetched archive and what loading
// recomputes over the store before any of the plugin's Lua runs (ADR 0018).
#ifndef ULSP_ENGINE_PLUGIN_TREE_HPP
#define ULSP_ENGINE_PLUGIN_TREE_HPP

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace ulsp::plugin {

struct TreeFile {
    std::string path; // relative, '/'-separated
    std::string bytes;
};

/// At most this many files and this many bytes per plugin: in an archive, and
/// in a stored tree read back.
inline constexpr std::size_t max_tree_files = 2048;
inline constexpr std::size_t max_tree_bytes = std::size_t{64} << 20U;

/// `sha256:<hex>` of the listing `<sha256 of bytes>  <path>\n` over `files`,
/// which must be sorted by path, bytewise: the `content` of a ulsp.lock entry.
/// Throws `IntegrityError` for a path holding a control character: a newline
/// in a path could spell another file's line of the listing.
std::string content_hash(const std::vector<TreeFile>& files);

/// The regular files under `dir`, sorted by path. Throws `IntegrityError`
/// naming `dir` and the fix when it is not a directory, holds a link or a
/// special file or a file name with a control character, exceeds the limits
/// above (checked before a file is read), or cannot be read: nothing
/// `ulsp plugin install` wrote.
std::vector<TreeFile> read_tree(const std::filesystem::path& dir);

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_TREE_HPP
