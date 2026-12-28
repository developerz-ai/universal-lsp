// Which files a scan for names may leave closed: those whose code has none of them, going by
// what was indexed (analysis/extract/code_words.hpp), and that are on disk what was indexed.
//
// The second half is asked of the disk, a stat a file and an answer (engine/index/disk_looks.hpp),
// and not of the index. That the watcher told of nothing is no proof: it tells late, or not at all
// once its limit is reached, and "nothing uses this" would be wrong with nothing in the answer to
// show it.
#ifndef ULSP_ENGINE_SRC_INDEX_KNOWN_WORDS_HPP
#define ULSP_ENGINE_SRC_INDEX_KNOWN_WORDS_HPP

#include "engine/index/disk_looks.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

class KnownWords {
public:
    /// For one pass over the files, for `names`: views the caller keeps.
    KnownWords(const IndexSnapshot& snap, const NameScan& scan,
               std::vector<std::string_view> names);
    KnownWords(const KnownWords&) = delete;
    KnownWords& operator=(const KnownWords&) = delete;
    KnownWords(KnownWords&&) = delete;
    KnownWords& operator=(KnownWords&&) = delete;
    ~KnownWords() = default;

    /// Whether `file` has to be opened. Looked at once, however often it is asked.
    bool may_have_one(std::uint32_t file);

private:
    bool look(std::uint32_t file) const;

    const IndexSnapshot& snap_;
    std::filesystem::path root_;
    std::vector<std::string_view> names_;
    DiskLooks own_;
    /// The answer's, else `own_`. Null: every file is opened.
    DiskLooks* looks_ = nullptr;
    std::vector<std::optional<bool>> known_; // by file
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_KNOWN_WORDS_HPP
