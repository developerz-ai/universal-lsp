#include "lsp/renamed_defs.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/index/file_record.hpp"
#include "lsp/documents.hpp"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <mutex>
#include <set>
#include <stop_token>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::name_byte;

/// Qualified name, kind and ordinal (ADR 0009).
using Identity = std::tuple<std::string, DefKind, std::uint32_t>;

std::string_view full_name(const FileFacts& facts, std::uint32_t def) {
    return facts.str(facts.defs.qualified_name[def]);
}

std::string_view own_name(const FileFacts& facts, std::uint32_t def) {
    return facts.str(facts.defs.name[def]);
}

/// What stands before its own name: `shop.Row.` of `shop.Row.price`.
std::string_view place_of(const FileFacts& facts, std::uint32_t def) {
    const auto full = full_name(facts, def);
    const auto own = own_name(facts, def);
    return full.ends_with(own) ? full.substr(0, full.size() - own.size()) : full;
}

std::map<Identity, std::uint32_t> identities(const FileFacts& facts) {
    std::map<Identity, std::uint32_t> out;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        out.emplace(
            Identity{std::string(full_name(facts, d)), facts.defs.kind[d], facts.defs.ordinal[d]},
            d);
    }
    return out;
}

/// The rows of `facts` that `other` has no definition like.
std::vector<std::uint32_t> without(const FileFacts& facts,
                                   const std::map<Identity, std::uint32_t>& other) {
    std::vector<std::uint32_t> out;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (!other.contains(Identity{std::string(full_name(facts, d)), facts.defs.kind[d],
                                     facts.defs.ordinal[d]})) {
            out.push_back(d);
        }
    }
    return out;
}

/// The names of what is declared in `def`.
std::set<std::string_view> members(const FileFacts& facts, std::uint32_t def) {
    std::set<std::string_view> out;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.parent[d] == def) {
            out.insert(own_name(facts, d));
        }
    }
    return out;
}

/// Whether `a` may be `b` under another name: a type has some member still, or never had one.
bool alike(const FileFacts& indexed, std::uint32_t a, const FileFacts& live, std::uint32_t b) {
    if (!analysis::extract::owns_members(indexed.defs.kind[a])) {
        return indexed.called_with(a) == live.called_with(b);
    }
    const auto before = members(indexed, a);
    const auto after = members(live, b);
    if (before.empty() || after.empty()) {
        return before.empty() && after.empty();
    }
    for (const auto name : before) {
        if (after.contains(name)) {
            return true;
        }
    }
    return false;
}

/// Whether the file writes `name` anywhere: what is called so then may be something else.
bool writes(const FileFacts& facts, std::string_view name) {
    for (const auto* column : {&facts.defs.name, &facts.refs.name, &facts.refs.receiver_type,
                               &facts.imports.bound_names, &facts.bindings.name}) {
        for (const auto each : *column) {
            if (facts.str(each) == name) {
                return true;
            }
        }
    }
    return false;
}

} // namespace

RenamedDefs::RenamedDefs(const FileFacts& indexed, const FileFacts& live) {
    const auto of_live = identities(live);
    const auto gone = without(indexed, of_live);
    const auto fresh = gone.empty() ? gone : without(live, identities(indexed));
    if (fresh.empty()) {
        return;
    }

    struct Pair {
        std::vector<std::uint32_t> gone;
        std::vector<std::uint32_t> fresh;
    };

    // By where they stand and what they are.
    std::map<std::pair<std::string_view, DefKind>, Pair> places;
    for (const auto d : gone) {
        places[{place_of(indexed, d), indexed.defs.kind[d]}].gone.push_back(d);
    }
    for (const auto d : fresh) {
        places[{place_of(live, d), live.defs.kind[d]}].fresh.push_back(d);
    }
    for (const auto& [place, pair] : places) {
        if (pair.gone.empty() || pair.gone.size() != pair.fresh.size()) {
            continue;
        }
        const auto old = own_name(indexed, pair.gone.front());
        const auto called = own_name(live, pair.fresh.front());
        bool same = old != called && !old.empty() && !writes(indexed, called);
        for (std::size_t i = 0; same && i < pair.gone.size(); ++i) {
            same = own_name(indexed, pair.gone[i]) == old &&
                   own_name(live, pair.fresh[i]) == called &&
                   alike(indexed, pair.gone[i], live, pair.fresh[i]);
        }
        for (std::size_t i = 0; same && i < pair.gone.size(); ++i) {
            const auto full = full_name(live, pair.fresh[i]);
            const auto [known, first] =
                names.try_emplace(std::string(full_name(indexed, pair.gone[i])), full);
            if (first || known->second == full) {
                called_before.emplace(pair.fresh[i], pair.gone[i]);
            }
        }
    }
    if (names.empty()) {
        return;
    }
    for (const auto d : gone) {
        const auto its = of_live.find(
            Identity{translated(place_of(indexed, d)) + std::string(own_name(indexed, d)),
                     indexed.defs.kind[d], indexed.defs.ordinal[d]});
        if (its != of_live.end()) {
            now.emplace(d, its->second);
            was.emplace(its->second, d);
        }
    }
}

std::string RenamedDefs::translated(std::string_view full) const {
    // The nearest around it that is called otherwise: that one has the names of those further out.
    auto end = full.size();
    while (end > 0) {
        if (const auto known = names.find(full.substr(0, end)); known != names.end()) {
            return known->second + std::string(full.substr(end));
        }
        do {
            --end;
        } while (end > 0 && name_byte(full[end]) == name_byte(full[end - 1]));
    }
    return std::string(full);
}

std::shared_ptr<const RenamedDefs>
DocView::renamed(const std::shared_ptr<const indexer::FileRecord>& record,
                 const std::stop_token& stop) const {
    const FileFacts& buffer = facts(stop);
    const std::scoped_lock lock(compared_mutex_);
    if (renamed_.first != record) {
        renamed_ = {record,
                    std::make_shared<const RenamedDefs>(record->extracted->facts(), buffer)};
    }
    return renamed_.second;
}

} // namespace ulsp::lsp::detail
