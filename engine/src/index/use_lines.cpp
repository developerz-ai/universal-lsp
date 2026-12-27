#include "engine/index/use_lines.hpp"

#include "engine/core/hash.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/file_text.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::RefContext;

/// Whether the scope of `sites` writes the name in more than one way.
bool written_apart(const IndexSnapshot& snap, const std::vector<ReferenceSite>& sites) {
    if (sites.size() < 2) {
        return false;
    }
    std::set<std::pair<std::uint32_t, std::uint32_t>> places;
    for (const ReferenceSite& site : sites) {
        places.emplace(site.begin, site.end); // `a.load().load()`: two of them start in one place
    }
    const auto& facts = snap.files()[sites.front().file]->extracted->facts();
    std::optional<WrittenWay> first;
    for (std::uint32_t ref = 0; ref < facts.refs.size() && !places.empty(); ++ref) {
        const auto at = facts.refs.range[ref].bytes;
        if (places.erase({at.begin, at.end}) == 0) {
            continue;
        }
        const auto way = written_way(facts, ref, false);
        if (first.value_or(way) != way) {
            return true;
        }
        first = way;
    }
    return false;
}

class UseSites {
public:
    UseSites(const IndexSnapshot& snap, const NameScan& scan, std::span<const UseEdge> edges)
        : snap_(snap), scan_(scan) {
        for (const auto& edge : edges) {
            sources_[edge.used].push_back(edge.user);
        }
        for (auto& [used, sources] : sources_) {
            std::ranges::sort(sources);
            const auto duplicate = std::ranges::unique(sources);
            sources.erase(duplicate.begin(), duplicate.end());
        }
    }

    std::vector<std::uint32_t> lines(const UseEdge& edge) {
        const Row row = snap_.graph().ref(edge.used).row;
        if (row == kNoIndex) {
            return {}; // a file is imported, not named
        }
        const std::string name(snap_.symbols().name(row));
        const auto* lang = snap_.languages().find(snap_.symbols().language(row));
        const bool tracked =
            lang != nullptr && std::ranges::any_of(lang->rules().runs, [&](const auto& rule) {
                return rule.target == name;
            });
        std::vector<ReferenceSite> sites;
        if (tracked) {
            const auto [it, fresh] = exact_.try_emplace(edge.used);
            if (fresh) {
                for (auto& site : reference_sites(snap_, edge.used, {}, sources_.at(edge.used))) {
                    it->second[site.source].push_back(std::move(site));
                }
            }
            sites = it->second[edge.user];
        } else {
            sites = named(edge.user, name);
        }
        if (sites.empty() && name.ends_with('=')) { // Ruby's `x.level = 1` calls `level=`
            sites = named(edge.user, name.substr(0, name.size() - 1));
        }
        if (sites.empty()) {
            sites = otherwise(edge);
        } else if (!tracked && written_apart(snap_, sites)) {
            leave_others(edge.used, name, sites);
        }
        std::vector<std::uint32_t> out;
        out.reserve(sites.size());
        for (const ReferenceSite& site : sites) {
            out.push_back(site.line + 1);
        }
        std::ranges::sort(out);
        const auto again = std::ranges::unique(out);
        out.erase(again.begin(), again.end());
        return out;
    }

private:
    /// Where `user` writes `name`; its imports, which stand for the whole file, for want of any
    /// other alone.
    std::vector<ReferenceSite> named(std::uint32_t user, std::string_view name) const {
        std::vector<ReferenceSite> sites;
        sites_in_source(snap_, user, name, true, sites);
        const bool used = std::ranges::any_of(sites, [](const auto& s) { return !s.import; });
        std::erase_if(sites, [&](const ReferenceSite& s) { return used && s.import; });
        return sites;
    }

    /// The uses that do not write the name: `new Till(3)`, `start()` of `import { open as start }`.
    std::vector<ReferenceSite> otherwise(const UseEdge& edge) {
        const auto [at, fresh] = otherwise_.try_emplace(edge.used);
        if (fresh) {
            at->second = construction_sites(snap_, edge.used);
            auto aliases = alias_sites(snap_, edge.used);
            at->second.insert(at->second.end(), aliases.begin(), aliases.end());
        }
        std::vector<ReferenceSite> out;
        std::ranges::copy_if(at->second, std::back_inserter(out),
                             [&](const ReferenceSite& s) { return s.source == edge.user; });
        return out;
    }

    /// Leaves of `sites`, all of one file, those that the text proves to be of `used`, or for
    /// want of any those that it does not say to be another's.
    void leave_others(std::uint32_t used, std::string_view name,
                      std::vector<ReferenceSite>& sites) const {
        const auto& record = *snap_.files()[sites.front().file];
        const FileText text(scan_, record.path);
        if (!text.present() || core::hash128(text.view()) != record.content) {
            return;
        }
        std::vector<SitePlace> places;
        places.reserve(sites.size());
        for (const ReferenceSite& s : sites) {
            places.push_back({s.file, identifier_in(text.view(), {s.begin, s.end}, name).begin});
        }
        const auto meanings = site_meanings(snap_, used, places, scan_);
        const auto proven = [](SiteMeaning m) {
            return m == SiteMeaning::subject || m == SiteMeaning::listed;
        };
        const bool any = std::ranges::any_of(meanings, proven);
        std::vector<ReferenceSite> kept;
        for (std::size_t i = 0; i < sites.size(); ++i) {
            if (any ? proven(meanings[i]) : meanings[i] != SiteMeaning::other) {
                kept.push_back(std::move(sites[i]));
            }
        }
        sites = std::move(kept);
    }

    const IndexSnapshot& snap_;
    const NameScan& scan_;
    std::map<std::uint32_t, std::vector<ReferenceSite>> otherwise_; // by symbol
    std::map<std::uint32_t, std::vector<std::uint32_t>> sources_;
    std::map<std::uint32_t, std::map<std::uint32_t, std::vector<ReferenceSite>>> exact_;
};

} // namespace

std::vector<std::vector<std::uint32_t>>
use_lines(const IndexSnapshot& snap, std::span<const UseEdge> edges, const NameScan& scan) {
    UseSites sites(snap, scan, edges);
    std::vector<std::vector<std::uint32_t>> out;
    out.reserve(edges.size());
    for (const UseEdge& edge : edges) {
        out.push_back(sites.lines(edge));
    }
    return out;
}

void tell_lines(const IndexSnapshot& snap, Relations& rel, std::size_t limit,
                const NameScan& scan) {
    for (auto* list : {&rel.incoming, &rel.outgoing}) {
        std::vector<UseEdge> edges;
        std::vector<std::size_t> at;
        for (std::size_t i = 0; i < std::min(limit, list->size()); ++i) {
            const Related& each = (*list)[i];
            if (is_dependency(each.edge.kind)) {
                edges.push_back(list == &rel.incoming ? UseEdge{each.node, rel.subject}
                                                      : UseEdge{rel.subject, each.node});
                at.push_back(i);
            }
        }
        auto lines = use_lines(snap, edges, scan);
        for (std::size_t k = 0; k < at.size(); ++k) {
            (*list)[at[k]].lines = std::move(lines[k]);
        }
    }
}

} // namespace ulsp::indexer
