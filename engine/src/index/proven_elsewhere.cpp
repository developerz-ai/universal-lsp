#include "index/proven_elsewhere.hpp"

#include "engine/index/callers.hpp"
#include "index/name_subject.hpp"
#include "index/single_refs.hpp"
#include "index/trusted_sites.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::RefContext;
using analysis::extract::Span;
using analysis::index::Row;

/// The places that are written, by file and in the order of the text.
class Written {
public:
    Written(std::span<const SitePlace> places, const std::set<std::uint32_t>& changed)
        : changed_(changed) {
        for (std::size_t i = 0; i < places.size(); ++i) {
            files_[places[i].file].emplace_back(places[i].begin, i);
        }
        for (auto& [file, here] : files_) {
            std::ranges::sort(here);
        }
    }

    using Places = std::vector<std::pair<std::uint32_t, std::size_t>>; // begin, index

    const std::map<std::uint32_t, Places>& files() const noexcept { return files_; }

    /// The one in `name`, whose quotes are no part of a place.
    static const std::pair<std::uint32_t, std::size_t>* in(const Places& places, Span name) {
        const auto at = std::ranges::lower_bound(places, std::pair(name.begin, std::size_t{0}));
        return at != places.end() && at->first < name.end ? &*at : nullptr;
    }

    bool has(std::uint32_t file, Span name) const {
        const auto here = files_.find(file);
        return changed_.contains(file) ||
               (here != files_.end() && in(here->second, name) != nullptr);
    }

private:
    std::map<std::uint32_t, Places> files_;
    const std::set<std::uint32_t>& changed_;
};

/// Whether definitions are left as they are, by node.
class LeftAlone {
public:
    LeftAlone(const IndexSnapshot& snap, std::string_view name, const Written& written)
        : snap_(snap), name_(name), written_(written) {}

    bool operator()(std::uint32_t node) {
        const auto [it, fresh] = known_.try_emplace(node, false);
        if (fresh) {
            it->second = ask(node);
        }
        return it->second;
    }

private:
    bool ask(std::uint32_t node) const {
        const auto& t = snap_.symbols();
        const Row row = snap_.graph().ref(node).row;
        if (row == kNoIndex) {
            return false; // a file: `const cart = require('./cart')` is one, and has the name
        }
        const auto a_case = [&](Row of) { return t.qualified_name(of).ends_with('>'); };
        if (t.name(row) == name_ || setter(t.name(row), name_)) {
            const Row type = name_owner(snap_, row); // of the constructor that is called what it is
            // The cases of a template are renamed with it, and a part of what is may be too.
            const auto renamed = [&](Row other) {
                return other != row && SymbolParts::possible(snap_, row, other) && written(other);
            };
            // Swift: neither is one that the labels of its arguments tell from what is.
            const auto labelled = [&](Row other) {
                return told_by_labels(snap_, row, other) && written(other);
            };
            return !a_case(row) && !a_case(type) && !written(row) &&
                   (type == row || !written(type)) &&
                   std::ranges::none_of(snap_.exact(name_), renamed) &&
                   std::ranges::none_of(snap_.exact(name_), labelled);
        }
        // `new Till()` runs `Till.constructor`. What else has another name, an import says.
        const Row type = type_of_member(snap_, row);
        return type != kNoIndex && t.name(type) == name_ && !a_case(type) && !written(type);
    }

    bool written(Row row) const {
        return std::ranges::any_of(snap_.graph().entity(snap_.row_node(row)), [&](auto twin) {
            const Row each = snap_.graph().ref(twin).row;
            const auto file = snap_.row_file(each);
            const auto& defs = snap_.files()[file]->extracted->surface().defs;
            return written_.has(file, defs.name_range[snap_.row_def(each)].bytes);
        });
    }

    const IndexSnapshot& snap_;
    std::string_view name_;
    const Written& written_;
    std::map<std::uint32_t, bool> known_;
};

} // namespace

std::vector<std::size_t> proven_elsewhere(const IndexSnapshot& snap, std::string_view name,
                                          std::span<const SitePlace> places,
                                          const std::set<std::uint32_t>& changed) {
    const Written written(places, changed);
    LeftAlone left_alone(snap, name, written);
    std::map<std::size_t, bool> elsewhere; // of each place a reference stands at
    for (const auto& [file, here] : written.files()) {
        const auto& record = *snap.files()[file];
        if (record.is_config() || changed.contains(file)) {
            continue;
        }
        const auto& facts = record.extracted->facts();
        const auto& refs = facts.refs;
        ProvenOf meant(snap, file, name);
        for (std::uint32_t r = 0; r < refs.size(); ++r) {
            if (facts.written(r) != name || refs.context[r] == RefContext::import ||
                refs.keyword_owner(r) != nullptr) {
                continue;
            }
            const auto* place = Written::in(here, refs.range[r].bytes);
            if (place == nullptr) {
                continue;
            }
            // `{ depth }` is two, the key and the variable: one of them is reason enough.
            const auto& nodes = meant.of(r, refs.enclosing[r]);
            auto& all = elsewhere.try_emplace(place->second, true).first->second;
            all = all && !nodes.empty() && !on_trust(snap, file, r) &&
                  std::ranges::all_of(nodes, std::ref(left_alone));
        }
    }
    std::vector<std::size_t> out;
    for (const auto& [place, all] : elsewhere) {
        if (all) {
            out.push_back(place);
        }
    }
    return out;
}

} // namespace ulsp::indexer
