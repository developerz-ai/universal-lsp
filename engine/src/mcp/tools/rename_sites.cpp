#include "mcp/tools/rename_sites.hpp"

#include "engine/core/error.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"
#include "index/proven_elsewhere.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <utility>

namespace ulsp::mcp::detail {
namespace {

using Kind = RenameSite::Kind;

constexpr std::size_t listed = 60;

std::string place_of(const indexer::IndexSnapshot& snap, const RenameSite& site) {
    return snap.files()[site.file]->path + ":" + std::to_string(site.line);
}

} // namespace

std::vector<std::string>
places_to_keep(const indexer::IndexSnapshot& snap, const OpenSites& open,
               std::initializer_list<const std::vector<indexer::NameUse>*> proven) {
    std::vector<std::string> out;
    const auto add = [&](std::uint32_t file, std::uint32_t line) {
        auto place = snap.files()[file]->path + ":" + std::to_string(line);
        if (std::ranges::find(out, place) == out.end()) {
            out.push_back(std::move(place));
        }
    };
    for (const RenameSite* site : open) {
        add(site->file, site->line);
    }
    for (const auto* uses : proven) {
        for (const auto& use : *uses) {
            add(use.file, use.line + 1);
        }
    }
    return out;
}

std::string open_reason(const OpenSites& open, bool more) {
    const auto definitions =
        static_cast<std::size_t>(std::ranges::count(open, Kind::definition, &RenameSite::kind));
    const std::size_t uses = open.size() - definitions;
    std::string out;
    if (uses != 0) {
        out = std::to_string(uses) + (more ? "+" : "") + (uses == 1 ? " use is" : " uses are") +
              " not proven to mean this symbol";
    }
    if (definitions != 0) {
        out += (out.empty() ? "" : " and ") + std::to_string(definitions) +
               (definitions == 1 ? " place is" : " places are") +
               " of another definition that may be this symbol's";
    }
    return out;
}

std::string open_site_lines(const indexer::IndexSnapshot& snap, const OpenSites& open) {
    std::string out;
    for (const auto& [kind, title] :
         {std::pair{Kind::unexplained, "unexplained uses of the name, no edge says what they mean"},
          std::pair{Kind::candidate, "candidate uses, the receiver's type is not proven"},
          std::pair{Kind::definition,
                    "other definitions that may be this symbol's, and their uses"}}) {
        const auto count = std::ranges::count(open, kind, &RenameSite::kind);
        if (count == 0) {
            continue;
        }
        out += std::string(title) + " (" + std::to_string(count) + "):\n";
        std::size_t shown = 0; // lines: what is on one is read, and kept, together
        std::string last;
        for (const RenameSite* site : open) {
            if (site->kind != kind) {
                continue;
            }
            const auto place = place_of(snap, *site);
            if (std::exchange(last, place) != place && shown++ < listed) {
                out += "- " + place + "  " + site->code + "\n";
            }
        }
        if (shown > listed) {
            out += "- +" + std::to_string(shown - listed) + " more\n";
        }
    }
    return out;
}

std::vector<RenameSite> leave_proven_elsewhere(const indexer::IndexSnapshot& snap,
                                               std::string_view name, const Keep& keep,
                                               std::vector<RenameSite>& sites) {
    std::vector<indexer::SitePlace> written;
    std::vector<std::size_t> of; // each one's index among the sites
    for (std::size_t i = 0; i < sites.size(); ++i) {
        if (sites[i].kind == Kind::proven ||
            !keep.covers(snap.files()[sites[i].file]->path, sites[i].line)) {
            written.push_back({sites[i].file, sites[i].begin});
            of.push_back(i);
        }
    }
    std::vector<RenameSite> out;
    std::vector<RenameSite> left;
    const auto elsewhere = indexer::proven_elsewhere(snap, name, written);
    auto next = elsewhere.begin();
    for (std::size_t i = 0; i < sites.size(); ++i) {
        const bool leave = next != elsewhere.end() && of[*next] == i;
        (leave ? out : left).push_back(std::move(sites[i]));
        next += leave ? 1 : 0;
    }
    sites = std::move(left);
    return out;
}

std::string elsewhere_lines(const indexer::IndexSnapshot& snap,
                            const std::vector<RenameSite>& sites) {
    std::string out;
    for (const RenameSite& site : std::span(sites).first(std::min(sites.size(), listed))) {
        out += "- " + place_of(snap, site) + "\n";
    }
    if (sites.size() > listed) {
        out += "- +" + std::to_string(sites.size() - listed) + " more\n";
    }
    return out.empty() ? out
                       : "left as they are, proven to mean another symbol of the name (" +
                             std::to_string(sites.size()) + "):\n" + out;
}

edit::TextEdit name_edit(std::string_view path, std::string_view before, std::uint32_t begin,
                         std::string_view name, std::string text) {
    const auto there = before.substr(std::min<std::size_t>(begin, before.size()), name.size());
    if (there != name) {
        throw core::InvariantError(
            "mcp::name_edit",
            "'" + core::one_line(std::string(core::utf8::head(there, name.size()))) +
                "' stands at byte " + std::to_string(begin) + " of " + std::string(path) +
                ", and not '" + std::string(name) + "'; nothing was written",
            "report it: a place to rename is one where the name stands");
    }
    return {begin, begin + static_cast<std::uint32_t>(name.size()), std::move(text)};
}

} // namespace ulsp::mcp::detail
