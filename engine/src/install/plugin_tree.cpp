#include "engine/install/plugin_tree.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <system_error>
#include <utility>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

constexpr std::size_t kBlock = 512;
/// Per entry, top-level directory included. Far above any plugin layout, far
/// below what makes the per-directory collision pass expensive.
constexpr std::size_t max_path_bytes = 1024;
constexpr std::size_t max_path_depth = 32;

core::IntegrityError broken(const std::string& problem) {
    return core::IntegrityError("install::read_plugin_archive", problem,
                                "the forge's archive is not a plain file tree; a plugin "
                                "repository holds only regular files (docs/plugins/"
                                "distribution.md)");
}

/// A NUL-terminated (or full-width) header field.
std::string_view field(std::string_view block, std::size_t offset, std::size_t width) {
    const std::string_view raw = block.substr(offset, width);
    return raw.substr(0, raw.find('\0'));
}

std::optional<std::size_t> octal(std::string_view text) {
    while (!text.empty() && (text.back() == ' ' || text.back() == '\0')) {
        text.remove_suffix(1);
    }
    while (!text.empty() && text.front() == ' ') {
        text.remove_prefix(1);
    }
    std::size_t value = 0;
    for (const char c : text) {
        if (c < '0' || c > '7' || value > (std::numeric_limits<std::size_t>::max() >> 3U)) {
            return std::nullopt;
        }
        value = (value << 3U) | static_cast<std::size_t>(c - '0');
    }
    return value;
}

/// The value of `key` in pax records (`<length> <key>=<value>\n`, where
/// <length> counts the whole record). nullopt when absent or malformed.
std::optional<std::string> pax_value(std::string_view records, std::string_view key) {
    while (!records.empty()) {
        const std::size_t space = records.find(' ');
        std::size_t length = 0;
        for (const char c : records.substr(0, space)) {
            if (c < '0' || c > '9' || length > records.size()) {
                return std::nullopt;
            }
            length = length * 10 + static_cast<std::size_t>(c - '0');
        }
        if (space == std::string_view::npos || length <= space + 1 || length > records.size()) {
            return std::nullopt;
        }
        const std::string_view record = records.substr(space + 1, length - space - 2);
        if (record.starts_with(key) && record.substr(key.size()).starts_with('=')) {
            return std::string(record.substr(key.size() + 1));
        }
        records.remove_prefix(length);
    }
    return std::nullopt;
}

/// A name Windows hands to a device whatever directory it is in: CON, PRN,
/// AUX, NUL, CONIN$, CONOUT$, and COM/LPT followed by one digit or by one of
/// the superscript digits ¹ ² ³ — with or without an extension, and with
/// spaces before the dot.
bool device_name(std::string_view part) {
    std::string stem(part.substr(0, part.find('.')));
    while (!stem.empty() && stem.back() == ' ') {
        stem.pop_back();
    }
    std::transform(stem.begin(), stem.end(), stem.begin(),
                   [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; });
    for (const std::string_view device : {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"}) {
        if (stem == device) {
            return true;
        }
    }
    if (!stem.starts_with("COM") && !stem.starts_with("LPT")) {
        return false;
    }
    const std::string_view digit = std::string_view(stem).substr(3);
    return (digit.size() == 1 && digit[0] >= '0' && digit[0] <= '9') || digit == "\xC2\xB9" ||
           digit == "\xC2\xB2" || digit == "\xC2\xB3";
}

/// `name` below the archive's top-level directory, checked component by
/// component; empty for the top-level directory itself.
std::string below_top(std::string_view name, std::optional<std::string>& top) {
    while (name.starts_with("./")) {
        name.remove_prefix(2);
    }
    while (name.ends_with('/')) {
        name.remove_suffix(1);
    }
    const auto refuse = [&](const std::string& why) {
        return broken("entry '" + std::string(name) + "' " + why);
    };
    // Before anything is done per component or per prefix: a path a plugin has
    // no use for is not walked, copied or echoed.
    if (name.size() > max_path_bytes ||
        static_cast<std::size_t>(std::count(name.begin(), name.end(), '/')) > max_path_depth) {
        throw broken("an entry's path is longer than " + std::to_string(max_path_bytes) +
                     " bytes or deeper than " + std::to_string(max_path_depth) + " directories");
    }
    if (name.empty() || name.front() == '/') {
        throw refuse("is not a relative path");
    }
    for (const char c : name) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F ||
            std::string_view("\\:<>\"|?*").find(c) != std::string_view::npos) {
            throw refuse("has a control character or one of \\ : < > \" | ? * in its path");
        }
    }
    std::size_t start = 0;
    while (start <= name.size()) {
        const std::size_t end = std::min(name.find('/', start), name.size());
        const std::string_view part = name.substr(start, end - start);
        if (part.empty() || part == "." || part == "..") {
            throw refuse("leaves the plugin's directory");
        }
        // Windows drops a trailing dot or space and answers to device names:
        // such a file would land on another one, or on no file at all.
        if (part.back() == '.' || part.back() == ' ' || device_name(part)) {
            throw refuse("has a name Windows cannot store ('" + std::string(part) + "')");
        }
        start = end + 1;
    }
    const std::size_t slash = name.find('/');
    const std::string_view first = name.substr(0, slash);
    if (!top.has_value()) {
        top = std::string(first);
    } else if (*top != first) {
        throw refuse("is outside the archive's top-level directory '" + *top + "/'");
    }
    return slash == std::string_view::npos ? std::string() : std::string(name.substr(slash + 1));
}

std::string folded(std::string_view path) {
    std::string out(path);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return out;
}

/// Every directory of every path, spelled one way: `Docs/a` beside `docs/b`
/// is two directories on Linux and one on Windows and macOS, where the tree
/// written would no longer hash to its pin. A file and a directory that
/// differ only by case collide the same way.
void refuse_case_collisions(const std::vector<TreeFile>& files) {
    std::map<std::string, std::string, std::less<>> spelled; // folded directory -> as written
    for (const TreeFile& file : files) {
        for (std::size_t slash = file.path.find('/'); slash != std::string::npos;
             slash = file.path.find('/', slash + 1)) {
            const std::string dir = file.path.substr(0, slash);
            const auto [it, added] = spelled.try_emplace(folded(dir), dir);
            if (!added && it->second != dir) {
                throw broken("directories '" + it->second + "' and '" + dir +
                             "' differ only by letter case");
            }
        }
    }
    for (const TreeFile& file : files) {
        if (const auto it = spelled.find(folded(file.path)); it != spelled.end()) {
            throw broken("file '" + file.path + "' and directory '" + it->second +
                         "' differ only by letter case");
        }
    }
}

void sort_by_path(std::vector<TreeFile>& files) {
    std::sort(files.begin(), files.end(),
              [](const TreeFile& a, const TreeFile& b) { return a.path < b.path; });
}

} // namespace

PluginTree read_plugin_archive(std::string_view tar) {
    PluginTree tree;
    std::optional<std::string> top;
    std::optional<std::string> next_name; // from a preceding pax 'x' header
    std::set<std::string, std::less<>> seen;
    bool ended = false;
    std::size_t at = 0;
    while (tar.size() - at >= kBlock) {
        const std::string_view block = tar.substr(at, kBlock);
        if (std::ranges::all_of(block, [](char c) { return c == '\0'; })) {
            // The end-of-archive marker is two zero blocks: one alone is a
            // download cut inside the marker.
            ended = tar.size() - at >= 2 * kBlock &&
                    std::ranges::all_of(tar.substr(at + kBlock, kBlock),
                                        [](char c) { return c == '\0'; });
            break;
        }
        const std::optional<std::size_t> size = octal(field(block, 124, 12));
        if (!size) {
            throw broken("an entry's size field is not octal");
        }
        const std::size_t data = at + kBlock;
        if (*size > tar.size() - data) {
            throw broken("an entry runs past the end of the archive");
        }
        const char type = block[156];
        std::string name(field(block, 0, 100));
        if (field(block, 257, 5) == "ustar") {
            if (const std::string_view prefix = field(block, 345, 155); !prefix.empty()) {
                std::string joined(prefix);
                joined += '/';
                joined += name;
                name = std::move(joined);
            }
        }
        const std::string_view body = tar.substr(data, *size);
        if (type == 'g') {
            if (std::optional<std::string> comment = pax_value(body, "comment");
                comment.has_value() && tree.commit.empty()) {
                tree.commit = std::move(*comment);
            }
        } else if (type == 'x') {
            next_name = pax_value(body, "path");
        } else {
            if (next_name.has_value()) {
                name = std::move(*next_name);
                next_name.reset();
            }
            std::string path = below_top(name, top);
            if (type == '0' || type == '\0') {
                if (path.empty()) {
                    throw broken("file '" + name + "' is not inside a top-level directory");
                }
                if (!seen.insert(folded(path)).second) {
                    throw broken("'" + path +
                                 "' appears twice, or differs from another path "
                                 "only by letter case");
                }
                if (tree.files.size() == max_tree_files) {
                    throw broken("it holds more than " + std::to_string(max_tree_files) + " files");
                }
                tree.files.push_back({std::move(path), std::string(body)});
            } else if (type != '5') {
                throw broken("entry '" + name + "' is a link or a special file (tar type '" +
                             std::string(1, type) + "')");
            }
        }
        const std::size_t padded = (*size + kBlock - 1) / kBlock * kBlock;
        if (padded > tar.size() - data) {
            throw broken("an entry's padding runs past the end of the archive");
        }
        at = data + padded;
    }
    // A download cut between two entries looks like a smaller, valid archive
    // unless the marker every tar ends with is asked for.
    if (!ended) {
        throw broken("it ends without the end-of-archive marker: the download is incomplete");
    }
    sort_by_path(tree.files);
    refuse_case_collisions(tree.files);
    return tree;
}

void write_tree(const fs::path& dir, const std::vector<TreeFile>& files) {
    for (const TreeFile& file : files) {
        const fs::path path = dir / fs::path(file.path);
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(file.bytes.data(), static_cast<std::streamsize>(file.bytes.size()));
        out.close();
        if (!out) {
            throw core::IoError("install::write_tree", "cannot write " + path.generic_string(),
                                "check the disk space and permissions of the plugin store");
        }
    }
}

} // namespace ulsp::install
