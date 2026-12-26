// Code of another language, or of the same, that a file shows and does not run: where each
// piece is, and what of it says nothing of the file.
#include "collector.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <string_view>
#include <utility>

namespace ulsp::analysis::extract::detail {

bool of_a_whole_file(const parse::Match& match, std::span<const Role> roles) {
    return std::ranges::any_of(match.captures, [&](const auto& c) {
        switch (roles[c.id].kind) {
        case RoleKind::package:
        case RoleKind::import:
        case RoleKind::import_part:
        case RoleKind::import_reexport:
        case RoleKind::import_project:
        case RoleKind::test:
        case RoleKind::test_suite:
        case RoleKind::test_named:
        case RoleKind::route:
        case RoleKind::def_until:
            return true;
        default:
            return false;
        }
    });
}

void Collector::enter(const parse::InjectionRegion& region, std::string_view language,
                      bool document) {
    quoted_ = region.apart;
    if (!region.apart && !document) {
        return; // `<script>` in a page: the page's own code
    }
    // The fences of a document that are of one language are one program: an example goes on.
    const auto program = document ? 0U : static_cast<std::uint32_t>(snippets_.size());
    for (const auto& range : region.ranges) {
        snippets_.push_back({{range.start_byte, range.end_byte}, language, program});
    }
}

void Collector::add_snippets(FileFacts& f) {
    std::ranges::sort(snippets_, {}, [](const Snippet& s) { return s.span.begin; });
    std::map<std::pair<std::string_view, std::uint32_t>, StrRef> ids;
    for (const auto& [span, language, program] : snippets_) {
        const auto [id, added] = ids.try_emplace({language, program});
        if (added) {
            id->second = {.offset = static_cast<std::uint32_t>(f.strings.size()),
                          .length = static_cast<std::uint32_t>(language.size())};
            f.strings += language;
        }
        f.snippets.push_back(span);
        f.snippet_languages.push_back(id->second);
    }
}

} // namespace ulsp::analysis::extract::detail
