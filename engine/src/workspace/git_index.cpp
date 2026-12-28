#include "engine/workspace/git_index.hpp"

#include "engine/core/error.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/workspace/gitignore.hpp"
#include "workspace/dir_reader.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace ulsp::workspace {
namespace {

namespace fs = std::filesystem;

/// Ten times the largest monorepo's. A name in format 4 is spelled as a difference
/// from the one before, so a small file can ask for much more text than it holds.
constexpr std::uint64_t max_index_file = std::uint64_t{1} << 30;
constexpr std::size_t max_text = std::size_t{1} << 29;
constexpr std::size_t max_path = 4096;

[[noreturn]] void damaged(const std::string& problem) {
    throw core::IntegrityError("workspace::parse_git_index", problem,
                               "check it with `git status`; `git read-tree HEAD` writes a new one");
}

/// Big-endian fields of bytes nobody vouches for: a read past the end is an error.
class Bytes {
public:
    explicit Bytes(std::string_view bytes) : bytes_(bytes) {}

    std::size_t size() const noexcept { return bytes_.size(); }

    std::string_view slice(std::size_t at, std::size_t length) const {
        if (at > bytes_.size() || length > bytes_.size() - at) {
            damaged("it ends at byte " + std::to_string(bytes_.size()) + ", inside " +
                    std::to_string(length) + " bytes read at " + std::to_string(at));
        }
        return bytes_.substr(at, length);
    }

    std::uint64_t number(std::size_t at, std::size_t length) const {
        std::uint64_t value = 0;
        for (const char c : slice(at, length)) {
            value = (value << 8U) | static_cast<unsigned char>(c);
        }
        return value;
    }

    std::size_t u16(std::size_t at) const { return static_cast<std::size_t>(number(at, 2)); }

    std::size_t u32(std::size_t at) const { return static_cast<std::size_t>(number(at, 4)); }

private:
    std::string_view bytes_;
};

enum class EntryKind : std::uint8_t {
    file,
    submodule,
    absent, // a symbolic link, or what a sparse checkout left off the disk
    unnamed // a split index's change to an entry of the shared one, which names it
};

/// The path of an entry in format 4: how much of the previous one to drop, then the rest.
void apply_difference(const Bytes& bytes, std::size_t& at, std::string& name) {
    std::uint64_t drop = bytes.number(at, 1);
    std::uint64_t byte = drop;
    drop &= 0x7FU;
    ++at;
    while ((byte & 0x80U) != 0) {
        byte = bytes.number(at++, 1);
        drop = ((drop + 1) << 7U) | (byte & 0x7FU);
        if (drop > max_path) {
            break;
        }
    }
    if (drop > name.size()) {
        damaged("an entry drops " + std::to_string(drop) + " bytes of a path of " +
                std::to_string(name.size()));
    }
    name.resize(name.size() - static_cast<std::size_t>(drop));
}

/// Hands each entry of one index file to `sink(position, path, kind)` and returns the
/// body of its `link` extension: nullopt for an index that is not split.
template <class Sink>
std::optional<std::string_view> read_entries(std::string_view text, ObjectFormat format,
                                             const Sink& sink) {
    const Bytes bytes(text);
    if (bytes.slice(0, 4) != "DIRC") {
        damaged("it does not start with DIRC");
    }
    const std::size_t version = bytes.u32(4);
    if (version < 2 || version > 4) {
        damaged("its format is " + std::to_string(version) + "; ulsp reads 2, 3 and 4");
    }
    const std::size_t count = bytes.u32(8);
    const auto id_bytes = static_cast<std::size_t>(format);
    constexpr std::size_t mode_offset = 24;
    constexpr std::size_t stat_bytes = 40; // ctime, mtime, dev, ino, mode, uid, gid, size
    std::string name;
    std::size_t text_read = 0;
    std::size_t at = 12;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t start = at;
        const std::size_t type = bytes.u32(at + mode_offset) >> 12U;
        const std::size_t flags = bytes.u16(at + stat_bytes + id_bytes);
        at += stat_bytes + id_bytes + 2;
        bool on_disk = true;
        if ((flags & 0x4000U) != 0) { // extended
            constexpr std::size_t skip_worktree = 0x4000;
            on_disk = (bytes.u16(at) & skip_worktree) == 0;
            at += 2;
        }
        if (version == 4) {
            apply_difference(bytes, at, name);
        } else {
            name.clear();
        }
        const std::size_t end = text.substr(0, at + max_path + 1).find('\0', at);
        if (end == std::string_view::npos || name.size() + (end - at) > max_path) {
            damaged("entry " + std::to_string(i) + " has a path without an end, or over " +
                    std::to_string(max_path) + " bytes");
        }
        name += text.substr(at, end - at);
        text_read += name.size();
        if (text_read > max_text) {
            damaged("its paths are over 512 MiB of text");
        }
        // Formats 2 and 3 pad an entry with 1 to 8 NULs to a multiple of 8.
        at = version == 4 ? end + 1 : start + ((end - start + 8) & ~std::size_t{7});
        constexpr std::size_t regular = 010;
        constexpr std::size_t gitlink = 016;
        sink(i, std::string_view(name),
             name.empty()      ? EntryKind::unnamed
             : !on_disk        ? EntryKind::absent
             : type == regular ? EntryKind::file
             : type == gitlink ? EntryKind::submodule
                               : EntryKind::absent);
    }
    // Extensions, up to the checksum that ends the file.
    std::optional<std::string_view> link;
    while (at + 8 + id_bytes <= bytes.size()) {
        const std::string_view name_of = bytes.slice(at, 4);
        const std::string_view body = bytes.slice(at + 8, bytes.u32(at + 4));
        at += 8 + body.size();
        if (name_of == "link") {
            link = body;
        } else if (name_of != "sdir" && name_of.front() >= 'a' && name_of.front() <= 'z') {
            damaged("it needs the extension '" + std::string(name_of) +
                    "', which ulsp does not read");
        }
    }
    if (at + id_bytes != bytes.size()) {
        damaged("it is " + std::to_string(bytes.size()) + " bytes long, its contents end at " +
                std::to_string(at));
    }
    return link;
}

/// git's EWAH bitmap over `positions` entries: runs of equal words, each followed by
/// words spelled out.
std::vector<bool> bitmap(const Bytes& bytes, std::size_t positions) {
    std::vector<bool> out(positions, false);
    const std::size_t words = bytes.u32(4);
    std::size_t at = 0; // the bit the next word starts at
    for (std::size_t i = 0; i < words;) {
        const std::uint64_t run = bytes.number(8 + i * 8, 8);
        const std::uint64_t same = (run >> 1U) & 0xFFFFFFFFU;
        const auto spelled = static_cast<std::size_t>(run >> 33U);
        const std::size_t after =
            static_cast<std::size_t>(std::min<std::uint64_t>(positions, at + same * 64));
        if ((run & 1U) != 0) {
            std::fill(out.begin() + static_cast<std::ptrdiff_t>(at),
                      out.begin() + static_cast<std::ptrdiff_t>(after), true);
        }
        at = after;
        ++i;
        if (spelled > words - i) {
            damaged("a bitmap of " + std::to_string(words) + " words asks for " +
                    std::to_string(spelled) + " after word " + std::to_string(i));
        }
        for (const std::size_t last = i + spelled; i < last; ++i) {
            const std::uint64_t word = bytes.number(8 + i * 8, 8);
            for (std::size_t bit = 0; bit < 64 && at < positions; ++bit, ++at) {
                out[at] = ((word >> bit) & 1U) != 0;
            }
        }
    }
    return out;
}

std::string hex(std::string_view bytes) {
    constexpr std::string_view digits = "0123456789abcdef";
    std::string out;
    for (const char c : bytes) {
        const auto byte = static_cast<unsigned char>(c);
        out += digits[byte >> 4U];
        out += digits[byte & 0xFU];
    }
    return out;
}

ObjectFormat object_format(const GitLayout& layout) {
    const auto config = read_config_if_exists(layout.common_dir / "config").value_or("");
    const auto named = git_config_value(config, "extensions", "objectformat");
    if (!named || *named == "sha1") {
        return ObjectFormat::sha1;
    }
    if (*named == "sha256") {
        return ObjectFormat::sha256;
    }
    damaged("the repository's object format is '" + *named + "'; ulsp reads sha1 and sha256");
}

core::MappedFile open_index(const fs::path& path) {
    const auto found = detail::stat_path(path).value();
    if (!found || found->kind != detail::EntryKind::file || found->stat.size > max_index_file) {
        damaged("'" + path.string() +
                (!found                                   ? "' is missing"
                 : found->kind != detail::EntryKind::file ? "' is not a regular file"
                                                          : "' is over 1 GiB"));
    }
    return core::MappedFile::read_source(path, {.max_bytes = max_index_file}).value();
}

} // namespace

std::size_t TrackedFiles::Paths::lower_bound(std::string_view path) const {
    std::size_t low = 0;
    for (std::size_t length = size(); length != 0;) {
        const std::size_t half = length / 2;
        if (at(low + half) < path) {
            low += half + 1;
            length -= half + 1;
        } else {
            length = half;
        }
    }
    return low;
}

void TrackedFiles::Paths::add(std::string_view path) {
    if (path.size() > max_text - text_.size()) {
        damaged("its paths are over 512 MiB of text");
    }
    text_ += path;
    ends_.push_back(static_cast<std::uint32_t>(text_.size()));
}

TrackedFiles::Range TrackedFiles::under(std::string_view dir) const {
    std::string bound(dir);
    bound += '/';
    const std::size_t begin = files_.lower_bound(bound);
    bound.back() = '0'; // the one after '/': the first path that is no longer below it
    return {begin, files_.lower_bound(bound)};
}

/// Paths in git's order, into the sorted lists of a TrackedFiles.
class GitIndexBuilder {
public:
    void add(std::string_view path, EntryKind kind) {
        if (any_ && path < last_) {
            damaged("'" + std::string(path) + "' comes after '" + last_ + "'");
        }
        const bool again = any_ && path == last_; // a conflict: up to three entries, one file
        any_ = true;
        if (again) {
            return;
        }
        last_ = path;
        if (kind == EntryKind::file) {
            out_.files_.add(path);
        } else if (kind == EntryKind::submodule) {
            out_.submodules_.add(path);
        }
    }

    TrackedFiles take() {
        out_.files_.shrink_to_fit();
        out_.submodules_.shrink_to_fit();
        return std::move(out_);
    }

private:
    TrackedFiles out_;
    std::string last_;
    bool any_ = false;
};

TrackedFiles parse_git_index(std::string_view index, ObjectFormat format,
                             const SharedIndex& shared) {
    const auto id_bytes = static_cast<std::size_t>(format);
    GitIndexBuilder whole;
    std::vector<std::pair<std::string, EntryKind>> entries; // of a split one: its own
    bool unnamed = false;
    const auto link =
        read_entries(index, format, [&](std::size_t, std::string_view path, EntryKind kind) {
            unnamed = unnamed || kind == EntryKind::unnamed;
            if (!unnamed) {
                whole.add(path, kind);
            }
        });
    const std::string_view base = link ? Bytes(*link).slice(0, id_bytes) : std::string_view();
    if (!link || base.find_first_not_of('\0') == std::string_view::npos) {
        if (unnamed) {
            damaged("an entry has no path");
        }
        return whole.take();
    }
    if (!shared) {
        damaged("it is split and its shared index is not at hand");
    }
    const std::string_view below = shared(hex(base));
    std::size_t positions = 0;
    read_entries(below, format, [&](std::size_t, std::string_view, EntryKind) { ++positions; });
    const std::vector<bool> deleted = link->size() == id_bytes
                                          ? std::vector<bool>(positions, false)
                                          : bitmap(Bytes(link->substr(id_bytes)), positions);
    read_entries(below, format, [&](std::size_t at, std::string_view path, EntryKind kind) {
        if (!deleted[at]) {
            entries.emplace_back(path, kind);
        }
    });
    read_entries(index, format, [&](std::size_t, std::string_view path, EntryKind kind) {
        if (kind != EntryKind::unnamed) {
            entries.emplace_back(path, kind);
        }
    });
    std::ranges::stable_sort(entries, {}, [](const auto& entry) { return entry.first; });
    GitIndexBuilder merged;
    for (const auto& [path, kind] : entries) {
        merged.add(path, kind);
    }
    return merged.take();
}

fs::path git_index_path(const GitLayout& layout) {
    return layout.git_dir / "index";
}

TrackedFiles read_git_index(const GitLayout& layout) {
    const fs::path path = git_index_path(layout);
    if (const auto found = detail::stat_path(path).value(); !found) {
        return {};
    }
    const core::MappedFile index = open_index(path);
    std::optional<core::MappedFile> shared;
    return parse_git_index(index.view(), object_format(layout), [&](const std::string& id) {
        shared.emplace(open_index(layout.git_dir / ("sharedindex." + id)));
        return shared->view();
    });
}

} // namespace ulsp::workspace
