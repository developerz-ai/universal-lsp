#include "index/scanned_files.hpp"

#include "engine/index/queries.hpp"
#include "index/index_layout.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>

namespace ulsp::indexer {

bool reads(std::string_view language, const Pass& pass) {
    const bool home = speech(language) == pass.group || uses_names_of(language, pass.group);
    return pass.abroad ? !home && !is_data(language) && speech(language) != speech("css") : home;
}

std::vector<UnreadFile> unreadable_for(const IndexSnapshot& snap, const Pass& pass) {
    std::vector<UnreadFile> out;
    if (const auto& all = snap.status().unreadable; all != nullptr && !pass.abroad) {
        std::ranges::copy_if(*all, std::back_inserter(out), [&](const UnreadFile& each) {
            const auto* language = snap.languages().detect(each.path, {});
            return each.path.ends_with('/') || (language != nullptr && reads(language->id(), pass));
        });
    }
    return out;
}

PassFiles::PassFiles(const IndexSnapshot& snap, const Pass& pass) {
    const FileLanguages& files = snap.layout().languages(snap.files());
    of_ = files.of;
    says_.reserve(files.names.size());
    for (const std::string& language : files.names) {
        says_.push_back({.can_spell = !language.empty() && reads(language, pass),
                         .words_tell = pass.abroad || speech(language) == pass.group ||
                                       words_are_whole(language, pass.group)});
    }
}

std::vector<std::string> languages_read(const IndexSnapshot& snap, const ScannedFiles& files,
                                        const Pass& pass) {
    const FileLanguages& all = snap.layout().languages(snap.files());
    std::vector<bool> there(all.names.size());
    for (std::uint32_t at = 0; at < files.size(); ++at) {
        there[all.of[files[at]]] = true;
    }
    std::vector<std::string> read;
    bool others = false;
    for (std::size_t i = 0; i < there.size(); ++i) {
        const std::string& language = all.names[i];
        if (!there[i] || language.empty()) {
            continue;
        }
        if (reads(language, {pass.group}) || (pass.abroad && reads(language, pass))) {
            read.push_back(language);
        } else {
            others = true;
        }
    }
    if (!others) {
        return {};
    }
    std::ranges::sort(read);
    return read;
}

} // namespace ulsp::indexer
