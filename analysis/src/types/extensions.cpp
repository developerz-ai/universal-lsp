// What a member read gives when the type has no such member: an extension seen
// where it is read (Kotlin), what a scope function returns (`apply`), or a
// parameter of the class header (C#).
#include "analysis/types/solver.hpp"

#include <algorithm>

namespace ulsp::analysis::types {
namespace {

constexpr std::uint64_t extension_key(Sym klass, Sym member) {
    return (std::uint64_t{klass} << 32U) | member;
}

} // namespace

std::uint32_t Solver::add_read(TermId object, Sym member, TermId out, const Provenance& why) {
    return add({.kind = ConstraintKind::member_read,
                .a = object,
                .b = out,
                .member = member,
                .first = here_,
                .count = 0,
                .why = why});
}

std::uint32_t Solver::add_read(TermId object, Sym member, TermId out, const Provenance& why,
                               Otherwise otherwise) {
    const auto index = add_read(object, member, out, why);
    otherwise_.emplace(index, otherwise);
    return index;
}

void Solver::enter_class(Sym klass) {
    within_.push_back({.klass = klass, .outer = here_});
    here_ = static_cast<std::uint32_t>(within_.size() - 1);
}

void Solver::leave_class() {
    here_ = within_[here_].outer;
}

TermId Solver::extension(Sym klass, Sym member) {
    auto& all = extensions_[extension_key(klass, member)];
    const auto within = within_[here_].klass;
    const auto it = std::ranges::find(all, within, &Extension::within);
    if (it != all.end()) {
        return it->type;
    }
    const auto fresh = store_.fresh_var(0);
    all.push_back({.within = within, .type = fresh});
    return fresh;
}

bool Solver::inherits(Sym klass, Sym from) const {
    std::vector<std::pair<Sym, int>> pending{{klass, 0}};
    while (!pending.empty()) {
        const auto [at, depth] = pending.back();
        pending.pop_back();
        if (at == from) {
            return true;
        }
        if (const auto* info = find_class(at); info != nullptr && depth < kMaxBaseDepth) {
            for (const auto base : info->bases) {
                pending.emplace_back(base, depth + 1);
            }
        }
    }
    return false;
}

TermId Solver::seen_extension(const Constraint& c) {
    if (!extended_.contains(c.member)) {
        return kNoId;
    }

    struct Found {
        std::uint64_t key;
        int depth;
    };

    std::vector<Found> receivers;
    for (const auto& [klass, depth] : searched_) {
        if (const auto key = extension_key(klass, c.member); extensions_.contains(key)) {
            receivers.push_back({.key = key, .depth = depth});
        }
    }
    std::ranges::sort(receivers, {}, &Found::depth);
    for (auto at = c.first;; at = within_[at].outer) {
        for (const auto& r : receivers) {
            for (const auto& e : extensions_.find(r.key)->second) {
                const auto within = within_[at].klass;
                const bool seen = within == kNoId ? e.within == kNoId
                                                  : e.within != kNoId && inherits(within, e.within);
                if (seen) {
                    return e.type;
                }
            }
        }
        if (at == 0) {
            return kNoId;
        }
    }
}

bool Solver::searched_whole() const {
    return std::ranges::all_of(searched_, [this](const auto& entry) {
        const auto* info = find_class(entry.first);
        return info != nullptr && (entry.second < kMaxBaseDepth || info->bases.empty());
    });
}

void Solver::read_missing(TermId object, const Constraint& c, std::uint32_t index) {
    if (const auto it = otherwise_.find(index); it != otherwise_.end()) {
        unify(c.b, it->second.called ? store_.function({}, it->second.type) : it->second.type,
              index);
        return;
    }
    read_elsewhere(object, c, index);
}

void Solver::read_elsewhere(TermId object, const Constraint& c, std::uint32_t index) {
    const auto it = otherwise_.find(index);
    if (it == otherwise_.end()) {
        unify(c.b, foreign(object, c.member), index);
        return;
    }
    std::string step(store_.name(c.member));
    if (it->second.called) { // what `apply()` returns, or the object
        const auto result = foreign(object, store_.intern(step + "()~"));
        unify(c.b, store_.function({}, result), index);
        return;
    }
    const auto otherwise = store_.shallow(subject(it->second.type));
    const Term& t = store_.term(otherwise);
    if (t.kind != TermKind::nominal || t.count != 0 || store_.is_scoped(t.name)) {
        return; // no name the resolver could look up
    }
    step += "~" + std::string(store_.name(t.name));
    unify(c.b, foreign(object, store_.intern(step)), index);
}

} // namespace ulsp::analysis::types
