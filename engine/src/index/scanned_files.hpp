// Which files a search for a name goes through (name_uses.cpp).
#ifndef ULSP_ENGINE_SRC_INDEX_SCANNED_FILES_HPP
#define ULSP_ENGINE_SRC_INDEX_SCANNED_FILES_HPP

#include "engine/index/name_uses.hpp"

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

/// Whether `pass` reads `file`.
bool can_spell(const IndexSnapshot& snap, std::uint32_t file, const Pass& pass);

/// Whether the code words of `file` say that it has no name that `pass` reads it for: what stands
/// in a string of a program is not among them.
bool words_tell(const IndexSnapshot& snap, std::uint32_t file, const Pass& pass);

/// The languages of the files in which a name of `pass` was looked for, before one `abroad` too;
/// none where the workspace has files of no other.
std::vector<std::string> languages_read(const IndexSnapshot& snap, const ScannedFiles& files,
                                        const Pass& pass);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SCANNED_FILES_HPP
