#include "analysis/types/term.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <limits>
#include <numeric>
#include <string>

namespace ulsp::analysis::types {
namespace {

std::uint64_t mix(std::uint64_t h, std::uint64_t v) noexcept {
    h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6U) + (h >> 2U);
    h *= 0xbf58476d1ce4e5b9ULL;
    return h ^ (h >> 31U);
}

} // namespace

TypeStore::TypeStore() {
    // TermId 0 is `unknown`: the absorbing element every reader can name.
    terms_.push_back({.kind = TermKind::unknown, .name = 0, .first = 0, .count = 0});
    chain_.push_back(kNoId);
}

Sym TypeStore::scoped_name(std::string_view spelling, std::uint32_t declaration) {
    const auto public_name = intern(spelling);
    auto key = std::to_string(declaration);
    key += ' ';
    key += spelling;
    const auto scoped = intern(key);
    scoped_names_.insert_or_assign(scoped, public_name);
    return scoped;
}

Sym TypeStore::name_in(std::string_view spelling, Sym nesting) {
    const auto scoped = scoped_name(spelling, nesting);
    written_in_.insert_or_assign(scoped, nesting);
    return scoped;
}

std::uint16_t TypeStore::place(Sym nesting) {
    if (places_.size() >= std::numeric_limits<std::uint16_t>::max()) {
        return 0; // nowhere: a name read there is not proven to mean its type
    }
    places_.push_back(nesting);
    return static_cast<std::uint16_t>(places_.size());
}

std::uint32_t TypeStore::declared_at(Sym sym) const {
    std::uint32_t at = kNoId;
    if (is_scoped(sym)) { // its key starts with the number
        const auto key = name(sym);
        std::from_chars(key.data(), key.data() + key.size(), at);
    }
    return at;
}

std::string_view TypeStore::display_name(Sym sym) const {
    const auto scoped = scoped_names_.find(sym);
    return name(scoped == scoped_names_.end() ? sym : scoped->second);
}

TermId TypeStore::cons(TermKind kind, std::uint32_t name, std::span<const TermId> args,
                       std::span<const Sym> labels) {
    std::uint64_t h = mix(static_cast<std::uint64_t>(kind), name);
    for (const auto a : args) {
        h = mix(h, a);
    }
    for (const auto l : labels) {
        h = mix(h, 0x100000000ULL | l);
    }
    const auto head = by_hash_.find(h);
    for (auto t = head == by_hash_.end() ? kNoId : head->second; t != kNoId; t = chain_[t]) {
        const Term& c = terms_[t];
        if (c.kind == kind && c.name == name && c.count == args.size() &&
            std::ranges::equal(this->args(t), args) &&
            std::ranges::equal(this->labels(t), labels)) {
            return t;
        }
    }
    const auto id = static_cast<TermId>(terms_.size());
    const auto first = static_cast<std::uint32_t>(args_.size());
    args_.insert(args_.end(), args.begin(), args.end());
    if (kind == TermKind::record) {
        // Labels share the argument index space: labels_[i] names args_[i].
        // Every record, `{}` included, extends labels_ to its range's end, so
        // labels(id) never starts past the store.
        labels_.resize(first, 0);
        labels_.insert(labels_.end(), labels.begin(), labels.end());
    }
    terms_.push_back({.kind = kind,
                      .name = name,
                      .first = first,
                      .count = static_cast<std::uint32_t>(args.size())});
    chain_.push_back(head == by_hash_.end() ? kNoId : head->second);
    by_hash_[h] = id;
    return id;
}

std::span<const TermId> TypeStore::args(TermId id) const {
    const Term& t = terms_[id];
    return std::span<const TermId>(args_).subspan(t.first, t.count);
}

std::span<const Sym> TypeStore::labels(TermId id) const {
    const Term& t = terms_[id];
    if (t.kind != TermKind::record) {
        return {};
    }
    if (std::uint64_t{t.first} + t.count > labels_.size()) {
        throw core::InvariantError(
            "types::TypeStore::labels",
            "record term " + std::to_string(id) + " spans labels [" + std::to_string(t.first) +
                ", " + std::to_string(t.first + t.count) + ") of " + std::to_string(labels_.size()),
            "cons must extend labels_ for every record term");
    }
    return std::span<const Sym>(labels_).subspan(t.first, t.count);
}

TermId TypeStore::prim(std::string_view name) {
    return cons(TermKind::prim, intern(name), {}, {});
}

TermId TypeStore::nominal(Sym name, std::span<const TermId> args) {
    return cons(TermKind::nominal, name, args, {});
}

TermId TypeStore::statics(Sym name) {
    return cons(TermKind::statics, name, {}, {});
}

TermId TypeStore::function(std::span<const TermId> params, TermId result, std::uint32_t scheme) {
    std::vector<TermId> all(params.begin(), params.end());
    all.push_back(result);
    return cons(TermKind::function, scheme, all, {});
}

TermId TypeStore::record(std::span<const Sym> labels, std::span<const TermId> types) {
    if (labels.size() != types.size()) {
        throw core::InvariantError("types::TypeStore::record",
                                   std::to_string(labels.size()) + " labels for " +
                                       std::to_string(types.size()) + " types",
                                   "pass one type per label");
    }
    std::vector<std::uint32_t> order(labels.size());
    std::iota(order.begin(), order.end(), 0U);
    // Stable: equal labels keep their source order, and the last of each run
    // (the last assignment) is the one kept.
    std::ranges::stable_sort(order,
                             [&](auto a, auto b) { return name(labels[a]) < name(labels[b]); });
    std::vector<Sym> ls;
    std::vector<TermId> ts;
    for (std::size_t i = 0; i < order.size(); ++i) {
        const auto k = order[i];
        if (i + 1 < order.size() && labels[order[i + 1]] == labels[k]) {
            continue;
        }
        ls.push_back(labels[k]);
        ts.push_back(types[k]);
    }
    return cons(TermKind::record, 0, ts, ls);
}

TermId TypeStore::table(std::uint32_t id) {
    return cons(TermKind::table, id, {}, {});
}

TermId TypeStore::union_of(std::span<const TermId> members) {
    std::vector<TermId> flat;
    for (const auto m : members) {
        if (terms_[m].kind == TermKind::union_) {
            const auto inner = args(m);
            flat.insert(flat.end(), inner.begin(), inner.end());
        } else {
            flat.push_back(m);
        }
    }
    std::ranges::sort(flat);
    const auto dup = std::ranges::unique(flat);
    flat.erase(dup.begin(), dup.end());
    if (std::ranges::find(flat, unknown()) != flat.end()) {
        return unknown();
    }
    if (flat.size() == 1) {
        return flat.front();
    }
    return cons(TermKind::union_, 0, flat, {});
}

TermId TypeStore::external(Sym callee) {
    return cons(TermKind::external, callee, {}, {});
}

TermId TypeStore::foreign(Sym member, TermId receiver) {
    const std::array<TermId, 1> args{receiver};
    return cons(TermKind::foreign, member, args, {});
}

TermId TypeStore::with_args(TermId id, std::span<const TermId> args) {
    const Term t = terms_[id];
    if (t.kind == TermKind::union_) {
        return union_of(args);
    }
    const auto old = labels(id); // of a record alone
    const std::vector<Sym> names(old.begin(), old.end());
    const auto made = cons(t.kind, t.name, args, names);
    if (t.kind == TermKind::foreign && made != id) {
        passed_.gives_any(made); // as `id` is, of which other calls passed something else
    }
    return made;
}

TermId TypeStore::fresh_var(std::uint32_t level) {
    const auto id = static_cast<VarId>(vars_.size());
    vars_.push_back(
        {.parent = id, .origin = id, .level = level, .binding = kNoId, .reason = kNoId, .rank = 0});
    const auto t = cons(TermKind::var, id, {}, {});
    var_terms_.push_back(t);
    return t;
}

VarId TypeStore::find(VarId id) {
    auto root = id;
    while (vars_[root].parent != root) {
        root = vars_[root].parent;
    }
    while (vars_[id].parent != root) {
        const auto next = vars_[id].parent;
        vars_[id].parent = root;
        id = next;
    }
    return root;
}

VarId TypeStore::find_const(VarId id) const {
    while (vars_[id].parent != id) {
        id = vars_[id].parent;
    }
    return id;
}

TermId TypeStore::shallow(TermId id) {
    while (terms_[id].kind == TermKind::var) {
        const auto root = find(terms_[id].name);
        const auto b = vars_[root].binding;
        if (b == kNoId) {
            return var_terms_[root];
        }
        id = b;
    }
    return id;
}

TermId TypeStore::shallow_const(TermId id) const {
    while (terms_[id].kind == TermKind::var) {
        const auto root = find_const(terms_[id].name);
        const auto b = vars_[root].binding;
        if (b == kNoId) {
            return var_terms_[root];
        }
        id = b;
    }
    return id;
}

} // namespace ulsp::analysis::types
