// Which files a search for a name goes through (name_uses.cpp).
#ifndef ULSP_ENGINE_SRC_INDEX_SCANNED_FILES_HPP
#define ULSP_ENGINE_SRC_INDEX_SCANNED_FILES_HPP

#include "engine/index/name_uses.hpp"
#include "engine/index/unread_files.hpp"

#include <algorithm>
#include <compare>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// The files that a scan goes through.
class ScannedFiles {
public:
    ScannedFiles(const IndexSnapshot& snap, const NameScan& scan) : snap_(snap), only_(scan.only) {}

    std::uint32_t size() const noexcept {
        return static_cast<std::uint32_t>(only_ ? only_->size() : snap_.files().size());
    }

    std::uint32_t operator[](std::uint32_t at) const { return only_ ? (*only_)[at] : at; }

    bool has(std::uint32_t file) const {
        return !only_ || std::ranges::binary_search(*only_, file);
    }

private:
    const IndexSnapshot& snap_;
    std::optional<std::span<const std::uint32_t>> only_;
};

/// The files one pass of a scan reads for the names of the languages `group`: those that share
/// names with them or, `abroad`, the code of every other language, for the names that it can use
/// bare (NameSubject::abroad).
struct Pass {
    std::string_view group;
    bool abroad = false;

    friend auto operator<=>(const Pass&, const Pass&) = default;
};

/// Whether `pass` reads the files of `language`: at home are those that share names with its
/// group's, or use them as a page does a script's.
bool reads(std::string_view language, const Pass& pass);

/// What `pass` would read and cannot (IndexStatus::unreadable). At home every directory too, and
/// every file whose language nobody knows, for they may have anything.
std::vector<UnreadFile> unreadable_for(const IndexSnapshot& snap, const Pass& pass);

/// Which files `pass` reads. That follows from their language, so it is worked out for each
/// language and looked up for each file.
class PassFiles {
public:
    PassFiles(const IndexSnapshot& snap, const Pass& pass);

    /// Whether `pass` reads `file`.
    bool can_spell(std::uint32_t file) const { return says_[of_[file]].can_spell; }

    /// Whether the code words of `file` say that it has no name that `pass` reads it for: what
    /// stands in a string of a program is not among them.
    bool words_tell(std::uint32_t file) const { return says_[of_[file]].words_tell; }

private:
    struct Says {
        bool can_spell = false;
        bool words_tell = false;
    };

    std::span<const std::uint16_t> of_; // the language of each file
    std::vector<Says> says_;            // by language
};

/// The languages of the files in which a name of `pass` was looked for, before one `abroad` too;
/// none where the workspace has files of no other.
std::vector<std::string> languages_read(const IndexSnapshot& snap, const ScannedFiles& files,
                                        const Pass& pass);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SCANNED_FILES_HPP
