#include "index/scanned_files.hpp"

#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"

#include <set>

namespace ulsp::indexer {

namespace {

/// Whether its files share names with those of `group`, or use them as a page does a script's.
bool at_home(std::string_view language, std::string_view group) {
    return speech(language) == group || uses_names_of(language, group);
}

} // namespace

bool can_spell(const IndexSnapshot& snap, std::uint32_t file, const Pass& pass) {
    const auto& record = *snap.files()[file];
    if (record.is_config()) {
        return false;
    }
    const auto language = record.language();
    const bool home = at_home(language, pass.group);
    return pass.abroad ? !home && !is_data(language) && speech(language) != speech("css") : home;
}

bool words_tell(const IndexSnapshot& snap, std::uint32_t file, const Pass& pass) {
    const auto language = snap.files()[file]->language();
    return pass.abroad || speech(language) == pass.group || words_are_whole(language, pass.group);
}

std::vector<std::string> languages_read(const IndexSnapshot& snap, const ScannedFiles& files,
                                        const Pass& pass) {
    std::set<std::string_view> read;
    std::set<std::string_view> other;
    for (std::uint32_t at = 0; at < files.size(); ++at) {
        const auto language = snap.files()[files[at]]->language();
        if (language.empty() || read.contains(language) || other.contains(language)) {
            continue;
        }
        const bool looked = can_spell(snap, files[at], {pass.group}) ||
                            (pass.abroad && can_spell(snap, files[at], pass));
        (looked ? read : other).insert(language);
    }
    return other.empty() ? std::vector<std::string>{}
                         : std::vector<std::string>(read.begin(), read.end());
}

} // namespace ulsp::indexer
