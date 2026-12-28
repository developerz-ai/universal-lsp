#include "engine/plugin/tree.hpp"

#include "engine/core/error.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/plugin/sha256.hpp"

#include <algorithm>
#include <cstdint>
#include <string_view>
#include <system_error>

namespace ulsp::plugin {
namespace fs = std::filesystem;

namespace {

core::IntegrityError not_a_tree(const fs::path& dir, const std::string& problem) {
    return core::IntegrityError("plugin::read_tree", dir.generic_string() + " " + problem,
                                "nothing `ulsp plugin install` wrote; delete " +
                                    dir.generic_string() + " and run `ulsp plugin install`");
}

bool has_control(std::string_view path) {
    return std::any_of(path.begin(), path.end(),
                       [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == 0x7F; });
}

} // namespace

std::string content_hash(const std::vector<TreeFile>& files) {
    std::string listing;
    for (const TreeFile& file : files) {
        // One line per file: a path holding a newline could spell another
        // file's line, and two different trees would then share a listing.
        if (has_control(file.path)) {
            throw core::IntegrityError("plugin::content_hash",
                                       "a file path holds a control character",
                                       "a plugin's file names are printable; such a tree is "
                                       "never hashed, stored or loaded");
        }
        listing.append(sha256_hex(file.bytes)).append("  ").append(file.path).append("\n");
    }
    return "sha256:" + sha256_hex(listing);
}

std::vector<TreeFile> read_tree(const fs::path& dir) {
    std::error_code ec;
    if (!fs::is_directory(fs::symlink_status(dir, ec))) {
        throw not_a_tree(dir, "is not a directory");
    }
    std::vector<TreeFile> files;
    std::uintmax_t total = 0;
    fs::recursive_directory_iterator it(dir, ec);
    for (const fs::recursive_directory_iterator end; !ec && it != end; it.increment(ec)) {
        const fs::file_status status = it->symlink_status(ec);
        if (ec) {
            break;
        }
        if (fs::is_directory(status)) {
            continue;
        }
        if (!fs::is_regular_file(status)) {
            throw not_a_tree(dir, "holds a link or a special file, " +
                                      it->path().lexically_relative(dir).generic_string());
        }
        if (has_control(it->path().lexically_relative(dir).generic_string())) {
            throw not_a_tree(dir, "holds a file whose name has a control character");
        }
        const std::uintmax_t size = it->file_size(ec);
        if (ec) {
            break;
        }
        if (files.size() == max_tree_files || size > max_tree_bytes - total) {
            throw not_a_tree(dir, "holds more than " + std::to_string(max_tree_files) +
                                      " files or " + std::to_string(max_tree_bytes) + " bytes");
        }
        const auto relative = it->path().lexically_relative(dir);
        auto file = core::MappedFile::read_source_beneath(dir, relative,
                                                          {.max_bytes = max_tree_bytes - total});
        if (!file) {
            throw not_a_tree(dir, "cannot be read: " + file.error().problem());
        }
        total += file.value().view().size();
        files.push_back({relative.generic_string(), std::string(file.value().view())});
    }
    if (ec) {
        throw not_a_tree(dir, "cannot be listed (" + ec.message() + ")");
    }
    std::sort(files.begin(), files.end(),
              [](const TreeFile& a, const TreeFile& b) { return a.path < b.path; });
    return files;
}

} // namespace ulsp::plugin
