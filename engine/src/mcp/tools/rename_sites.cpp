#include "mcp/tools/rename_sites.hpp"

#include "engine/core/count.hpp"
#include "engine/core/error.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"
#include "index/mutation_safety.hpp"
#include "index/proven_elsewhere.hpp"
#include "mcp/tools/bounded_lists.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <map>
#include <ranges>
#include <set>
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
    std::set<std::pair<std::uint32_t, std::uint32_t>> known;
    const auto add = [&](std::uint32_t file, std::uint32_t line) {
        if (known.emplace(file, line).second) {
            out.push_back(snap.files()[file]->path + ":" + std::to_string(line));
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

std::string kept_lines(const indexer::IndexSnapshot& snap, std::string_view name,
                       const SitesByPlace& kept) {
    std::string proven;
    std::size_t count = 0;
    for (const auto& [place, site] : kept) {
        if (site.kind == Kind::proven && ++count <= listed) {
            proven += "- " + place_of(snap, site) + "  " + site.code + "\n";
        }
    }
    if (count > listed) {
        proven += "- +" + std::to_string(count - listed) + " more\n";
    }
    std::string out;
    if (!kept.empty()) {
        out = "kept as they are: " + std::to_string(kept.size()) + "\n";
    }
    if (count != 0) {
        out += "proven uses among them, which still say `" + std::string(name) + "` (" +
               std::to_string(count) + "):\n" + proven;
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

render::Frame search_was_cut(const std::string& target, std::string_view name, std::size_t unread,
                             render::Call again) {
    render::Frame f;
    f.status = "refused";
    f.summary = target + ": the search for the uses of '" + std::string(name) +
                "' took all the time of this answer, " + core::counted(unread, "file") +
                " not read yet; nothing was written";
    f.body = "fix: ask again: the search goes on where it stopped\n";
    f.next.push_back(std::move(again));
    return f;
}

std::optional<render::Frame> before_the_edits(const ToolEnv& env, const RenameParams& params,
                                              const render::Call& again, const std::string& target,
                                              const std::vector<RenameSite>& sites,
                                              const std::function<std::string()>& open) {
    constexpr std::size_t many = 500; // files
    if (params.apply || env.session == nullptr || sites.size() < many || !env.deadline.passed()) {
        return std::nullopt;
    }
    std::size_t edits = 0;
    std::set<std::uint32_t> files;
    for (const RenameSite& site : sites) {
        if (site.kind == Kind::proven || params.allow_heuristic) {
            ++edits;
            files.insert(site.file);
        }
    }
    const auto call = again.without("keep").without("allow_heuristic");
    if (files.size() < many || !env.session->tell_first(call_key(env, call))) {
        return std::nullopt;
    }
    render::Frame f;
    f.status = "partial";
    f.retry_after_s = 1;
    f.summary = target + ": " + core::counted(edits, "edit") + " in " +
                core::counted(files.size(), "file") +
                " to make, and the search for them took the time of this answer; nothing was "
                "written";
    f.body = "fix: the same call again makes them and shows the diff. It may take longer than this "
             "one did: give it a minute\n" +
             (params.allow_heuristic ? "" : within(open(), room_beside(f, again)));
    f.next.push_back(again);
    return f;
}

std::string open_site_lines(const indexer::IndexSnapshot& snap, const OpenSites& open) {
    std::string out;
    for (const auto& [kind, title] :
         {std::pair{Kind::unexplained, "unexplained uses of the name, no edge says what they mean"},
          std::pair{Kind::candidate, "candidate uses, the receiver's type is not proven"},
          std::pair{Kind::trusted, "uses through an attribute that is also written on an object of "
                                   "no known class, which may be of the same"},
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
    return open.empty() ? out
                        : out + "fix: read those lines; list the ones that mean something else in "
                                "keep (\"path:line\", or a file or directory for all in it), then "
                                "allow_heuristic:true renames the rest with the proven ones\n";
}

std::vector<RenameSite> leave_proven_elsewhere(const indexer::IndexSnapshot& snap,
                                               std::string_view name,
                                               std::vector<RenameSite>& sites) {
    std::vector<indexer::SitePlace> written;
    written.reserve(sites.size());
    std::ranges::transform(sites, std::back_inserter(written), [](const RenameSite& site) {
        return indexer::SitePlace{site.file, site.begin};
    });
    std::vector<RenameSite> out;
    std::vector<RenameSite> left;
    const auto elsewhere = indexer::proven_elsewhere(snap, name, written);
    auto next = elsewhere.begin();
    for (std::size_t i = 0; i < sites.size(); ++i) {
        const bool leave = next != elsewhere.end() && *next == i;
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

std::string presumed_lines(const indexer::IndexSnapshot& snap,
                           const std::vector<indexer::NameUse>& uses,
                           const std::vector<RenameSite>& sites,
                           const std::vector<RenameSite>& elsewhere) {
    constexpr std::size_t files = 20; // each on a line
    constexpr std::size_t lines = 20; // of a file
    std::set<std::pair<std::uint32_t, std::uint32_t>> told;
    for (const auto* each : {&sites, &elsewhere}) {
        for (const RenameSite& site : *each) {
            told.emplace(site.file, site.begin);
        }
    }
    std::map<std::string_view, std::set<std::uint32_t>> left; // by path
    std::size_t count = 0;
    for (const auto& use : uses) {
        if (!told.contains({use.file, use.begin})) {
            left[snap.files()[use.file]->path].insert(use.line + 1);
            ++count;
        }
    }
    if (count == 0) {
        return {};
    }
    std::string out =
        "left as they are, for what the name is read of there is taken to be something "
        "else, and nothing proves it (" +
        std::to_string(count) + "):\n";
    for (const auto& [path, at] : left | std::views::take(files)) {
        out += "- " + std::string(path) + ":";
        std::string_view gap = " ";
        for (const auto line : at | std::views::take(lines)) {
            out += std::string(std::exchange(gap, ", ")) + std::to_string(line);
        }
        out += at.size() > lines ? ", +" + std::to_string(at.size() - lines) + " more\n" : "\n";
    }
    if (left.size() > files) {
        out += "- +" + std::to_string(left.size() - files) + " more files\n";
    }
    return out + "fix: read those lines, and edit by hand what does mean this symbol\n";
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

std::string_view name_at(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                         std::string_view text, std::uint32_t begin) {
    const auto name = snap.symbols().name(row);
    return text.substr(begin).starts_with(name)
               ? name
               : indexer::rename_identity(snap.symbols().language(row), name);
}

void keep_projected(std::vector<edit::TextEdit>& edits, const indexer::RenamedSpelling& spelled,
                    std::string_view name) {
    if (const auto at = spelled.kept) {
        // GCC 13 diagnoses a null dereference in vector::insert at the front.
        edits.push_back({*at, *at, std::string(name) + " = "});
        std::ranges::rotate(edits, std::prev(edits.end()));
    }
}

} // namespace ulsp::mcp::detail
