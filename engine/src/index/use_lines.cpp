#include "engine/index/use_lines.hpp"

#include "engine/core/hash.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/file_text.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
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
    UseSites(const IndexSnapshot& snap, const NameScan& scan) : snap_(snap), scan_(scan) {}

    UseLines of(const UseEdge& edge) {
        const Row row = snap_.graph().ref(edge.used).row;
        if (row == kNoIndex) {
            return {}; // a file is imported, not named
        }
        const std::string name(snap_.symbols().name(row));
        auto sites = named(edge, name);
        if (sites.empty() && name.ends_with('=')) { // Ruby's `x.level = 1` calls `level=`
            sites = named(edge, name.substr(0, name.size() - 1));
        }
        const auto unproven = std::ranges::stable_partition(sites, &ReferenceSite::certain);
        std::vector<ReferenceSite> open(unproven.begin(), unproven.end());
        if (edge.proof == EdgeProof::guess) { // what is proven another edge says
            if (!open.empty()) {
                sites = std::move(open);
            }
            if (written_apart(snap_, sites)) {
                leave_others(edge.used, name, sites);
            }
            return {lines_of(sites.empty() ? otherwise(edge) : sites), {}};
        }
        sites.erase(unproven.begin(), unproven.end());
        settle(edge.used, name, open, sites);
        return {lines_of(sites.empty() ? otherwise(edge) : sites), lines_of(open)};
    }

private:
    static std::vector<std::uint32_t> lines_of(const std::vector<ReferenceSite>& sites) {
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

    /// Where the user writes `name`; its imports, which stand for the whole file, for want of any
    /// other alone.
    std::vector<ReferenceSite> named(const UseEdge& edge, std::string_view name) const {
        auto sites =
            sites_between(snap_, edge.user, snap_.graph().entity(edge.used), name, edge.proof);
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

    /// What the text says of each of `sites`, all of one file; none where that changed since.
    std::vector<SiteMeaning> read(std::uint32_t used, std::string_view name,
                                  const std::vector<ReferenceSite>& sites) const {
        const auto& record = *snap_.files()[sites.front().file];
        const FileText text(scan_, record.path);
        if (!text.present() || core::hash128(text.view()) != record.content) {
            return {};
        }
        std::vector<SitePlace> places;
        places.reserve(sites.size());
        for (const ReferenceSite& s : sites) {
            places.push_back(
                {s.file, identifier_in(text.view(), {s.begin, s.end}, name).begin, s.certain});
        }
        return site_meanings(snap_, used, places, scan_);
    }

    /// Moves those of `open` to `proven` that the text proves to be of `used`, and drops those
    /// that it says to be another's.
    void settle(std::uint32_t used, std::string_view name, std::vector<ReferenceSite>& open,
                std::vector<ReferenceSite>& proven) const {
        const auto meanings = open.empty() ? std::vector<SiteMeaning>{} : read(used, name, open);
        if (meanings.empty()) {
            return;
        }
        std::vector<ReferenceSite> left;
        for (std::size_t i = 0; i < open.size(); ++i) {
            if (meanings[i] != SiteMeaning::other) {
                (meanings[i] == SiteMeaning::subject ? proven : left).push_back(std::move(open[i]));
            }
        }
        open = std::move(left);
    }

    /// Leaves of `sites`, all of one file, those that the text proves to be of `used`, or for
    /// want of any those that it does not say to be another's.
    void leave_others(std::uint32_t used, std::string_view name,
                      std::vector<ReferenceSite>& sites) const {
        const auto meanings = read(used, name, sites);
        if (meanings.empty()) {
            return;
        }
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
};

} // namespace

std::vector<UseLines> use_lines(const IndexSnapshot& snap, std::span<const UseEdge> edges,
                                const NameScan& scan) {
    UseSites sites(snap, scan);
    std::vector<UseLines> out;
    out.reserve(edges.size());
    for (const UseEdge& edge : edges) {
        out.push_back(sites.of(edge));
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
                const bool in = list == &rel.incoming;
                edges.push_back({in ? each.node : rel.subject, in ? rel.subject : each.node,
                                 proof_of(each.edge)});
                at.push_back(i);
            }
        }
        auto lines = use_lines(snap, edges, scan);
        for (std::size_t k = 0; k < at.size(); ++k) {
            (*list)[at[k]].use = std::move(lines[k]);
        }
    }
}

} // namespace ulsp::indexer
