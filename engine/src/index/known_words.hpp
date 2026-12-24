// Which files a scan for names may leave closed: those whose code has none of them, going by
// what was indexed (analysis/extract/code_words.hpp), and that are on disk what was indexed.
//
// The second half is asked of the disk, a stat a file, and not of the index. That the watcher
// told of nothing is no proof: it tells late, or not at all once its limit is reached, and
// "nothing uses this" would be wrong with nothing in the answer to show it.
#ifndef ULSP_ENGINE_SRC_INDEX_KNOWN_WORDS_HPP
#define ULSP_ENGINE_SRC_INDEX_KNOWN_WORDS_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "workspace/dir_reader.hpp"

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

class KnownWords {
public:
    /// For one pass over the files, for `names`: views the caller keeps.
    KnownWords(const IndexSnapshot& snap, const NameScan& scan,
               std::vector<std::string_view> names);

    /// Whether `file` has to be opened. Looked at once, however often it is asked.
    bool may_have_one(std::uint32_t file);

private:
    bool look(const workspace::detail::RootHandle& root, std::uint32_t file) const;

    const IndexSnapshot& snap_;
    std::vector<std::string_view> names_;
    /// Empty: every file is opened.
    std::optional<workspace::detail::RootHandle> root_;
    std::vector<std::optional<bool>> looked_; // by file
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_KNOWN_WORDS_HPP
