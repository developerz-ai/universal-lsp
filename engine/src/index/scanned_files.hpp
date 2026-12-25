// Which files a search for a name goes through (name_uses.cpp).
#ifndef ULSP_ENGINE_SRC_INDEX_SCANNED_FILES_HPP
#define ULSP_ENGINE_SRC_INDEX_SCANNED_FILES_HPP

#include "engine/index/name_uses.hpp"

#include <algorithm>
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

/// Whether `file` can spell a name of the languages `group`.
bool can_spell(const IndexSnapshot& snap, std::uint32_t file, std::string_view group);

/// Whether the code words of `file` say that it has no name of `group`: what stands in a
/// string of a program is not among them.
bool words_tell(const IndexSnapshot& snap, std::uint32_t file, std::string_view group);

/// The languages of the files in which a name of `group` was looked for; none where the workspace
/// has files of no other.
std::vector<std::string> languages_read(const IndexSnapshot& snap, const ScannedFiles& files,
                                        std::string_view group);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SCANNED_FILES_HPP
