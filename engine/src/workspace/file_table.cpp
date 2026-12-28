#include "engine/workspace/file_table.hpp"

#include "engine/core/error.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/workspace/defaults.hpp"

#include <algorithm>
#include <exception>
#include <iterator>
#include <limits>
#include <map>
#include <type_traits>
#include <utility>

namespace ulsp::workspace {
namespace {

/// Files per hashing task: enough to amortise the submit, few enough that
/// four workers share a 100-file batch.
constexpr std::size_t files_per_task = 32;

ContentRead read_one(const std::filesystem::path& root, const std::string& path,
                     std::uint64_t limit, const std::stop_token& stop) {
    const auto source = core::MappedFile::read_source_beneath(root, core::path_from_utf8(path),
                                                              {.max_bytes = limit, .stop = stop});
    if (!source) {
        return {std::nullopt, source.error().problem(),
                source.error().code() == core::ErrorCode::source_changed};
    }
    const auto& file = source.value();
    const auto bytes = file.view();
    const auto stamp = file.source_stamp();
    const FileStat revision{bytes.size(), stamp.mtime_ns, stamp.inode, stamp.change_ns};
    if (looks_binary(bytes)) {
        return {Content{{}, false, true}, {}, false, revision};
    }
    return {Content{core::hash128(bytes), looks_minified(bytes)}, {}, false, revision};
}

bool hash_less(core::Hash128 a, core::Hash128 b) {
    return a.high != b.high ? a.high < b.high : a.low < b.low;
}

constexpr std::int64_t racy_window_ns = 2'000'000'000;

std::int64_t touched_ns(const FileStat& stat) {
    return std::max(stat.mtime_ns, stat.change_ns);
}

/// Whether a write after `now_ns` gets another time than `touched_ns`.
bool over(std::int64_t touched_ns, std::int64_t now_ns) {
    return touched_ns <= std::numeric_limits<std::int64_t>::max() - racy_window_ns &&
           touched_ns + racy_window_ns < now_ns;
}

} // namespace

std::vector<ContentRead> read_contents(const std::filesystem::path& root,
                                       std::span<const std::string> paths,
                                       std::span<const std::uint64_t> size_hints,
                                       core::BackgroundPool& pool, const std::stop_token& stop,
                                       bool limit_to_hints) {
    if (size_hints.size() != paths.size()) {
        throw core::InvariantError("workspace::read_contents",
                                   "size_hints has " + std::to_string(size_hints.size()) +
                                       " entries for " + std::to_string(paths.size()) + " paths",
                                   "pass one size per path (0 when unknown)");
    }
    std::vector<ContentRead> out(paths.size());
    std::vector<core::TaskHandle> tasks;
    for (std::size_t begin = 0; begin < paths.size(); begin += files_per_task) {
        const std::size_t end = std::min(paths.size(), begin + files_per_task);
        std::uint64_t cost = 0;
        for (std::size_t i = begin; i < end; ++i) {
            cost += size_hints[i];
        }
        tasks.push_back(pool.submit(cost, [&, begin, end](const std::stop_token&) {
            for (std::size_t i = begin; i < end && !stop.stop_requested(); ++i) {
                const auto limit =
                    limit_to_hints ? std::min(size_hints[i], max_index_bytes) : max_index_bytes;
                out[i] = read_one(root, paths[i], limit, stop);
            }
        }));
    }
    // Wait for every task before rethrowing: each one writes into `out`.
    std::exception_ptr failure;
    for (const core::TaskHandle& task : tasks) {
        try {
            task.wait();
        } catch (...) {
            failure = failure ? failure : std::current_exception();
        }
    }
    if (failure) {
        std::rethrow_exception(failure);
    }
    return out;
}

FileTable FileTable::restore(std::vector<StoredFile> rows) {
    FileTable table;
    for (StoredFile& row : rows) {
        if ((row.flags & file_deleted) != 0 || table.index_.contains(row.path)) {
            throw core::InvariantError("workspace::FileTable::restore",
                                       "row '" + row.path + "' is a tombstone or a duplicate",
                                       "persist FileTable::stored(), which holds live rows once");
        }
        const core::FileId id(static_cast<std::uint32_t>(table.paths_.size()));
        table.paths_.emplace_back();
        table.stats_.emplace_back();
        table.hashes_.emplace_back();
        table.verified_ns_.emplace_back();
        table.language_.emplace_back();
        table.flags_.emplace_back();
        table.index_.emplace(row.path, id);
        table.store(id,
                    ObservedFile{std::move(row.path), row.stat, Content{row.hash, false}, row.flags,
                                 row.language},
                    row.verified_ns);
    }
    return table;
}

std::vector<StoredFile> FileTable::stored() const {
    std::vector<StoredFile> out;
    out.reserve(index_.size());
    for (const auto& [path, id] : index_) {
        const std::size_t row = id.value();
        out.push_back({path, stats_[row], hashes_[row], verified_ns_[row], flags_[row],
                       languages_[language_[row]]});
    }
    std::sort(out.begin(), out.end(),
              [](const StoredFile& a, const StoredFile& b) { return a.path < b.path; });
    return out;
}

bool proves(const FileStat& stat, std::int64_t verified_ns) {
    return over(touched_ns(stat), verified_ns);
}

std::uint64_t signature_of(const FileStat& stat) {
    static_assert(std::has_unique_object_representations_v<FileStat>);
    const auto hash = core::hash64({reinterpret_cast<const char*>(&stat), sizeof(stat)});
    return hash == 0 ? 1 : hash;
}

std::optional<core::FileId> FileTable::find(std::string_view path) const {
    const auto it = index_.find(path);
    return it == index_.end() ? std::nullopt : std::optional<core::FileId>(it->second);
}

bool FileTable::unchanged(core::FileId file, const FileStat& stat) const {
    const std::size_t row = file.value();
    return live(file) && stats_.at(row) == stat && proves(stat, verified_ns_[row]);
}

std::uint64_t FileTable::signature(core::FileId file) const {
    const FileStat& indexed = stats_.at(file.value());
    return unchanged(file, indexed) ? signature_of(indexed) : 0;
}

void FileTable::read_as(core::FileId file, core::Hash128 content) {
    hashes_.at(file.value()) = content;
    set_verified(file, never_verified);
}

std::vector<core::FileId> FileTable::take_due(std::int64_t now_ns, std::size_t files,
                                              std::uint64_t bytes) {
    std::vector<core::FileId> out;
    std::uint64_t held = 0;
    while (!waiting_.empty() && out.size() < files && held < bytes &&
           over(waiting_.begin()->first, now_ns)) {
        const core::FileId file = waiting_.begin()->second;
        const auto size = stats_[file.value()].size;
        if (!out.empty() && size > bytes - held) {
            break; // leave it at the front for the next batch
        }
        waiting_.erase(waiting_.begin());
        held += size; // a file larger than the budget goes alone, so the queue can advance
        out.push_back(file);
    }
    return out;
}

void FileTable::confirm(core::FileId file, std::int64_t now_ns) {
    set_verified(file, now_ns);
}

bool FileTable::doubt(std::int64_t to_ns) {
    bool any = false;
    for (std::uint32_t row = 0; row < rows(); ++row) {
        const core::FileId file(row);
        if (unchanged(file, stats_[row]) && !proves(stats_[row], to_ns)) {
            set_verified(file, never_verified);
            any = true;
        }
    }
    return any;
}

std::int64_t FileTable::last_verified() const {
    const auto last = std::ranges::max_element(verified_ns_);
    return last == verified_ns_.end() ? never_verified : *last;
}

void FileTable::set_verified(core::FileId f, std::int64_t verified_ns) {
    const FileStat& stat = stats_.at(f.value());
    verified_ns_[f.value()] = verified_ns;
    if (proves(stat, verified_ns)) {
        waiting_.erase({touched_ns(stat), f});
    } else {
        waiting_.emplace(touched_ns(stat), f);
    }
}

std::uint16_t FileTable::language_index(std::string_view language) {
    const auto it = std::find(languages_.begin(), languages_.end(), language);
    if (it != languages_.end()) {
        return static_cast<std::uint16_t>(it - languages_.begin());
    }
    if (languages_.size() > std::numeric_limits<std::uint16_t>::max()) {
        throw core::InvariantError("workspace::FileTable", "over 65535 distinct languages",
                                   "language overrides name plugin ids; there are dozens");
    }
    languages_.emplace_back(language);
    return static_cast<std::uint16_t>(languages_.size() - 1);
}

void FileTable::store(core::FileId f, ObservedFile&& file, std::int64_t verified_ns) {
    const std::size_t row = f.value();
    waiting_.erase({touched_ns(stats_[row]), f});
    stats_[row] = file.stat;
    hashes_[row] = file.content.hash;
    set_verified(f, verified_ns);
    language_[row] = language_index(file.language);
    flags_[row] = file.flags;
    paths_[row] = std::move(file.path);
}

TableDelta FileTable::apply(std::vector<ObservedFile> present, std::span<const std::string> gone,
                            std::int64_t verified_ns) {
    TableDelta delta;
    std::vector<ObservedFile> fresh;
    for (ObservedFile& file : present) {
        const auto id = find(file.path);
        if (!id) {
            fresh.push_back(std::move(file));
            continue;
        }
        // The same bytes in another language are not the same file to who parses them.
        const bool same =
            hashes_[id->value()] == file.content.hash && language(*id) == file.language;
        if (same && stats_[id->value()] != file.stat) {
            ++delta.touched;
        }
        if (!same) {
            delta.modified.push_back(*id);
        }
        store(*id, std::move(file), verified_ns);
    }

    // Candidates for a rename source, by content, in path order (deterministic pairing).
    std::vector<core::FileId> vanished;
    for (const std::string& path : gone) {
        if (const auto id = find(path)) {
            vanished.push_back(*id);
        }
    }
    std::sort(vanished.begin(), vanished.end(), [&](core::FileId a, core::FileId b) {
        return paths_[a.value()] < paths_[b.value()];
    });
    vanished.erase(std::unique(vanished.begin(), vanished.end()), vanished.end());
    std::multimap<core::Hash128, core::FileId, decltype(&hash_less)> by_hash(&hash_less);
    for (const core::FileId id : vanished) {
        by_hash.emplace(hashes_[id.value()], id);
    }
    std::sort(fresh.begin(), fresh.end(),
              [](const ObservedFile& a, const ObservedFile& b) { return a.path < b.path; });

    for (ObservedFile& file : fresh) {
        const auto match = by_hash.find(file.content.hash);
        if (match != by_hash.end()) {
            const core::FileId id = match->second;
            by_hash.erase(match);
            std::string from = paths_[id.value()];
            index_.erase(from);
            index_.emplace(file.path, id);
            store(id, std::move(file), verified_ns);
            delta.renamed.push_back({id, std::move(from)});
            continue;
        }
        if (paths_.size() >= std::numeric_limits<std::uint32_t>::max()) {
            throw core::InvariantError("workspace::FileTable", "FileId space exhausted",
                                       "a workspace holds far fewer than 2^32 files; rebuild it");
        }
        const core::FileId id(static_cast<std::uint32_t>(paths_.size()));
        paths_.emplace_back();
        stats_.emplace_back();
        hashes_.emplace_back();
        verified_ns_.emplace_back();
        language_.emplace_back();
        flags_.emplace_back();
        index_.emplace(file.path, id);
        store(id, std::move(file), verified_ns);
        delta.added.push_back(id);
    }

    for (const auto& [hash, id] : by_hash) {
        index_.erase(paths_[id.value()]);
        flags_[id.value()] = file_deleted;
        waiting_.erase({touched_ns(stats_[id.value()]), id});
        delta.removed.push_back(id);
    }
    std::sort(delta.removed.begin(), delta.removed.end());
    return delta;
}

std::vector<core::FileId> FileTable::live_under(std::span<const std::string> dirs) const {
    std::vector<core::FileId> out;
    for (const auto& [path, id] : index_) {
        // The last one not after `path` is the only one that can be above it.
        const auto after = std::ranges::upper_bound(dirs, path);
        if (after != dirs.begin() && path.starts_with(*std::prev(after))) {
            out.push_back(id);
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

} // namespace ulsp::workspace
