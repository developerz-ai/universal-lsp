#include "engine/index/use_lines.hpp"

#include "engine/core/hash.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/elixir_files.hpp"
#include "index/file_refs.hpp"
#include "index/file_text.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::RefContext;

/// Whether `user` writes the name in more than one way at `sites`, which are its own.
bool written_apart(const IndexSnapshot& snap, std::uint32_t user,
                   const std::vector<ReferenceSite>& sites, std::string_view name, FileRefs& read) {
    if (sites.size() < 2) {
        return false;
    }
    std::set<std::pair<std::uint32_t, std::uint32_t>> places;
    for (const ReferenceSite& site : sites) {
        places.emplace(site.begin, site.end); // `a.load().load()`: two of them start in one place
    }
    const NodeRef& from = snap.graph().ref(user);
    const auto scope = from.row == kNoIndex ? analysis::extract::kNone : snap.row_def(from.row);
    const auto& facts = snap.files()[from.file]->extracted->facts();
    std::optional<WrittenWay> first;
    for (const auto ref : read.of_name(from.file, std::span(&scope, 1), name)) {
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

/// The lines of several edges: what the text has to tell of any of them is asked at once, or a
/// file would be parsed for each function in it.
class UseSites {
public:
    UseSites(const IndexSnapshot& snap, const NameScan& scan, SymbolNodes together)
        : snap_(snap), scan_(scan), read_(snap) {
        for (const auto node : together) {
            const auto entity = snap.graph().entity(node);
            together_.insert(together_.end(), entity.begin(), entity.end());
        }
    }

    void add(const UseEdge& edge) {
        Use& use = uses_.emplace_back(edge);
        const Row row = snap_.graph().ref(edge.used).row;
        if (row == kNoIndex) {
            return; // a file is imported, not named
        }
        use.named = true;
        use.module = elixir_module(snap_.symbols(), row);
        std::string name(snap_.symbols().name(row));
        auto sites = named(edge, name);
        if (sites.empty() && name.ends_with('=')) { // Ruby's `x.level = 1` calls `level=`
            name.pop_back();
            sites = named(edge, name);
        }
        const bool imports = !sites.empty() && sites.front().import;
        if (imports) { // `go()` of `import { run as go }` says more, if the import is of it at all
            add_otherwise(use);
            if (!use.sites.empty() || !use.open.empty()) {
                return;
            }
        }
        const auto unproven = std::ranges::stable_partition(sites, &ReferenceSite::certain);
        std::vector<ReferenceSite> open(unproven.begin(), unproven.end());
        if (edge.proof == EdgeProof::guess) { // what is proven another edge says
            use.sites = std::move(open.empty() ? sites : open);
            if (imports || written_apart(snap_, edge.user, use.sites, name, read_)) {
                ask(use, name, use.sites);
            }
            return;
        }
        sites.erase(unproven.begin(), unproven.end());
        use.sites = std::move(sites);
        use.open = std::move(open);
        if (!use.open.empty()) {
            ask(use, name, use.open);
        }
    }

    /// Of each edge, in their order.
    std::vector<UseLines> lines() {
        std::vector<SymbolPlaces> asked;
        std::map<std::uint32_t, std::size_t> at;
        for (const auto& [used, places] : places_) {
            at.emplace(used, asked.size());
            asked.push_back({used, places});
        }
        const auto meanings = site_meanings(snap_, asked, scan_);
        std::vector<UseLines> out;
        out.reserve(uses_.size());
        for (Use& use : uses_) {
            if (use.asked != 0) {
                const std::span all(meanings[at.at(use.edge.used)]);
                const auto said = all.subspan(use.first, use.asked);
                use.edge.proof == EdgeProof::guess ? leave_others(use, said) : settle(use, said);
            }
            if (!use.named) {
                out.emplace_back();
                continue;
            }
            // `Till.open()` beside `Shop.Till.new()` uses the module as well.
            if (use.sites.empty() || use.module) {
                add_otherwise(use);
            }
            auto lines = lines_of(use.sites);
            auto open = lines_of(use.open);
            std::erase_if(open, [&](auto line) { return std::ranges::binary_search(lines, line); });
            out.push_back({std::move(lines), std::move(open)});
        }
        return out;
    }

private:
    struct Use {
        explicit Use(const UseEdge& of) : edge(of) {}

        UseEdge edge;
        bool named = false;               // by a symbol's name
        bool module = false;              // of Elixir, whose name code cuts
        std::vector<ReferenceSite> sites; // what proves the edge; of a guess, all it may be
        std::vector<ReferenceSite> open;  // what else may be the symbol
        std::size_t first = 0;            // of those asked about, in `places_`
        std::size_t asked = 0;
    };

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
    std::vector<ReferenceSite> named(const UseEdge& edge, std::string_view name) {
        auto sites = sites_between(snap_, edge.user, snap_.graph().entity(edge.used), name,
                                   edge.proof, together_, &read_);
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

    /// Gives `use` those of otherwise(): what another of the name may as well be meant by proves
    /// no edge.
    void add_otherwise(Use& use) {
        auto sites = otherwise(use.edge);
        const auto shared =
            std::ranges::stable_partition(sites, [](const ReferenceSite& s) { return !s.shared; });
        use.sites.insert(use.sites.end(), sites.begin(), shared.begin());
        use.open.insert(use.open.end(), shared.begin(), shared.end());
    }

    /// Has the text say of each of `sites`, all of one file, what it means; not where that changed
    /// since.
    void ask(Use& use, std::string_view name, const std::vector<ReferenceSite>& sites) {
        const std::uint32_t file = sites.front().file;
        if (!text_ || file != text_of_) { // those of one file stand together in an answer
            text_.emplace(scan_, snap_.files()[file]->path);
            text_of_ = file;
            fresh_ =
                text_->present() && core::hash128(text_->view()) == snap_.files()[file]->content;
        }
        if (!fresh_) {
            return;
        }
        auto& places = places_[use.edge.used];
        use.first = places.size();
        use.asked = sites.size();
        for (const ReferenceSite& s : sites) {
            places.push_back(
                {s.file, identifier_in(text_->view(), {s.begin, s.end}, name).begin, s.certain});
        }
    }

    /// Moves those of `use.open` to its proven ones that the text proves to be of the symbol, and
    /// drops those that it says to be another's. Of an import it may leave that to the edge.
    static void settle(Use& use, std::span<const SiteMeaning> meanings) {
        std::vector<ReferenceSite> left;
        for (std::size_t i = 0; i < use.open.size(); ++i) {
            const bool proven = meanings[i] == SiteMeaning::subject ||
                                (meanings[i] == SiteMeaning::listed && use.open[i].import);
            if (meanings[i] != SiteMeaning::other) {
                (proven ? use.sites : left).push_back(std::move(use.open[i]));
            }
        }
        use.open = std::move(left);
    }

    /// Leaves of `use.sites` those that the text proves to be of the symbol, or for want of any
    /// those that it does not say to be another's.
    static void leave_others(Use& use, std::span<const SiteMeaning> meanings) {
        const auto proven = [](SiteMeaning m) {
            return m == SiteMeaning::subject || m == SiteMeaning::listed;
        };
        const bool any = std::ranges::any_of(meanings, proven);
        std::vector<ReferenceSite> kept;
        for (std::size_t i = 0; i < use.sites.size(); ++i) {
            if (any ? proven(meanings[i]) : meanings[i] != SiteMeaning::other) {
                kept.push_back(std::move(use.sites[i]));
            }
        }
        use.sites = std::move(kept);
    }

    const IndexSnapshot& snap_;
    const NameScan& scan_;
    FileRefs read_;
    std::vector<std::uint32_t> together_; // with what is one with each
    std::vector<Use> uses_;
    std::map<std::uint32_t, std::vector<SitePlace>> places_;        // asked about, by symbol
    std::map<std::uint32_t, std::vector<ReferenceSite>> otherwise_; // by symbol
    std::optional<FileText> text_;                                  // of `text_of_`
    std::uint32_t text_of_ = 0;
    bool fresh_ = false; // it is what was indexed
};

} // namespace

std::vector<UseLines> use_lines(const IndexSnapshot& snap, std::span<const UseEdge> edges,
                                const NameScan& scan, SymbolNodes together) {
    UseSites uses(snap, scan, together);
    for (const UseEdge& edge : edges) {
        uses.add(edge);
    }
    return uses.lines();
}

void tell_lines(const IndexSnapshot& snap, Relations& rel, std::size_t limit, const NameScan& scan,
                SymbolNodes group) {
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
        const bool uses = list == &rel.incoming;
        auto lines = use_lines(snap, edges, scan, uses ? group : SymbolNodes{});
        for (std::size_t k = 0; k < at.size(); ++k) {
            (*list)[at[k]].use = std::move(lines[k]);
        }
    }
}

} // namespace ulsp::indexer
