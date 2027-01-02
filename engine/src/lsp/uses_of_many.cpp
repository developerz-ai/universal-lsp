#include "lsp/uses_of_many.hpp"

#include "engine/index/reference_sites.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

/// Whether the text has to be read for which of the sites of a symbol are its: an edge is of a
/// function, which may write the name for another thing too. Most names of a module are its alone,
/// and to read what uses them for each of them takes time with the square of their number.
class Doubts {
public:
    Doubts(const indexer::IndexSnapshot& snap, const std::filesystem::path& root)
        : snap_(snap), root_(root) {}

    /// Of reference_sites(), which are by file. No where indexer::settled_sites() gives the same.
    bool of(std::uint32_t node, std::span<const indexer::ReferenceSite> sites) {
        if (sites.empty()) {
            return false; // a constructor, which hundreds are called as
        }
        const auto& t = snap_.symbols();
        const auto row = snap_.graph().ref(node).row;
        const auto name = t.name(row);
        const auto entity = snap_.graph().entity(node);
        // In Python a name is whatever bound it last, and every import binds one.
        if (t.language(row) == "python" ||
            std::ranges::any_of(snap_.exact(name),
                                [&](Row other) {
                                    return std::ranges::find(entity, snap_.row_node(other)) ==
                                           entity.end();
                                }) ||
            !std::ranges::all_of(sites, &indexer::ReferenceSite::certain)) {
            return true;
        }
        const bool member = t.kind[row] == analysis::graph::NodeKind::method ||
                            t.kind[row] == analysis::graph::NodeKind::field;
        for (auto first = sites.begin(); first != sites.end();) {
            const auto last =
                std::find_if(first, sites.end(), [&](const indexer::ReferenceSite& site) {
                    return site.file != first->file;
                });
            const std::span here(first, last);
            const auto& bound = bound_in(first->file);
            const auto known = bound.find(name);
            const auto how = known == bound.end() ? Bound::once : known->second;
            const bool imported = std::ranges::any_of(here, &indexer::ReferenceSite::import);
            if (how == Bound::outside ||
                (imported && (member || how == Bound::open || first->file == snap_.row_file(row) ||
                              !alone(here)))) {
                return true;
            }
            first = last;
        }
        return false;
    }

private:
    /// What the imports of a file do with a name.
    enum class Bound : std::uint8_t {
        once,
        open,    // several bind it, or one of a block
        outside, // one brings it from outside of the workspace
    };

    const std::map<std::string_view, Bound>& bound_in(std::uint32_t file) {
        const auto [known, fresh] = bound_.try_emplace(file);
        if (!fresh) {
            return known->second;
        }
        const auto& record = *snap_.files()[file];
        const auto language = record.language();
        auto& words =
            words_.try_emplace(indexer::speech(language), snap_, root_, language).first->second;
        const FileFacts& facts = record.extracted->facts();
        const auto& imports = facts.imports;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            const bool outside = words.outside(facts.str(imports.spec[i]), language);
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                const auto at = imports.first_bound[i] + k;
                const auto how = outside                             ? Bound::outside
                                 : imports.bound_visible[at].empty() ? Bound::once
                                                                     : Bound::open;
                const auto [name, first] =
                    known->second.try_emplace(facts.str(imports.bound_names[at]), how);
                if (!first) {
                    name->second = std::max({name->second, how, Bound::open});
                }
            }
        }
        return known->second;
    }

    /// Whether the name stands alone at one of `here`, the sites of a file: what its one import
    /// binds is then what the index has an edge to.
    bool alone(std::span<const indexer::ReferenceSite> here) const {
        const auto& refs = snap_.files()[here.front().file]->extracted->facts().refs;
        return std::ranges::any_of(here, [&](const indexer::ReferenceSite& site) {
            const auto ref = std::ranges::lower_bound(
                refs.range, site.begin, {}, [](const auto& range) { return range.bytes.begin; });
            return !site.import && ref != refs.range.end() && ref->bytes.begin == site.begin &&
                   refs.receiver[static_cast<std::size_t>(ref - refs.range.begin())].length == 0;
        });
    }

    const indexer::IndexSnapshot& snap_;
    const std::filesystem::path& root_;
    std::map<std::string_view, indexer::WorkspaceWords> words_; // by the languages that go together
    std::map<std::uint32_t, std::map<std::string_view, Bound>> bound_; // by file
};

} // namespace

UsesOfMany::UsesOfMany(Service& service, const indexer::SnapshotPtr& snap,
                       const std::vector<Symbol>& symbols, const std::stop_token& stop)
    : refs(*snap) {
    std::vector<std::uint32_t> open;
    const Symbol* any = nullptr;
    std::optional<Doubts> doubts;
    for (const Symbol& symbol : symbols) {
        if (symbol.snap != snap || symbol.row == kNoRow) {
            continue;
        }
        if (!doubts) {
            doubts.emplace(*snap, symbol.folder->root);
        }
        const auto node = snap->row_node(symbol.row);
        auto sites = indexer::reference_sites(*snap, node, {}, &refs);
        if (doubts->of(node, sites)) {
            open.push_back(node);
            any = &symbol;
        } else {
            settled.emplace(node, std::move(sites));
        }
    }
    if (any == nullptr) {
        return;
    }
    auto told = indexer::settled_sites(*snap, open, name_scan(service, *any, 0, stop), false);
    for (std::size_t i = 0; i < open.size(); ++i) {
        settled.emplace(open[i], std::move(told[i]));
    }
}

} // namespace ulsp::lsp::detail
