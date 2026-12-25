#include "index/scanned_files.hpp"

#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"

#include <set>

namespace ulsp::indexer {

bool can_spell(const IndexSnapshot& snap, std::uint32_t file, std::string_view group) {
    const auto& record = *snap.files()[file];
    return !record.is_config() &&
           (speech(record.language()) == group || uses_names_of(record.language(), group));
}

bool words_tell(const IndexSnapshot& snap, std::uint32_t file, std::string_view group) {
    const auto language = snap.files()[file]->language();
    return speech(language) == group || words_are_whole(language, group);
}

std::vector<std::string> languages_read(const IndexSnapshot& snap, const ScannedFiles& files,
                                        std::string_view group) {
    std::set<std::string_view> read;
    std::set<std::string_view> other;
    for (std::uint32_t at = 0; at < files.size(); ++at) {
        const auto language = snap.files()[files[at]]->language();
        if (language.empty() || read.contains(language) || other.contains(language)) {
            continue;
        }
        (can_spell(snap, files[at], group) ? read : other).insert(language);
    }
    return other.empty() ? std::vector<std::string>{}
                         : std::vector<std::string>(read.begin(), read.end());
}

} // namespace ulsp::indexer
