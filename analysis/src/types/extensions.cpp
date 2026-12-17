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

void Solver::enter_function() {
    within_.push_back({.klass = within_[here_].klass, .outer = here_, .function = true});
    here_ = static_cast<std::uint32_t>(within_.size() - 1);
}

void Solver::local_extension(Sym klass, Sym member) {
    local_extensions_[extension_key(klass, member)].insert(here_);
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

int Solver::distance(Sym klass, Sym from) const {
    int nearest = -1;
    std::vector<std::pair<Sym, int>> pending{{klass, 0}};
    while (!pending.empty()) {
        const auto [at, depth] = pending.back();
        pending.pop_back();
        if (at == from) {
            nearest = nearest < 0 ? depth : std::min(nearest, depth);
            continue;
        }
        if (const auto* info = find_class(at); info != nullptr && depth < kMaxBaseDepth) {
            for (const auto base : info->bases) {
                pending.emplace_back(base, depth + 1);
            }
        }
    }
    return nearest;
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
    // The functions declaring a local one, of the class or of one above it.
    std::vector<const FlatSet<std::uint32_t>*> locals;
    for (const auto& [klass, depth] : searched_) {
        const auto key = extension_key(klass, c.member);
        if (extensions_.contains(key)) {
            receivers.push_back({.key = key, .depth = depth});
        }
        if (const auto it = local_extensions_.find(key); it != local_extensions_.end()) {
            locals.push_back(&it->second);
        }
    }
    std::ranges::sort(receivers, {}, &Found::depth);
    for (auto at = c.first;; at = within_[at].outer) {
        if (within_[at].function) {
            // A local one of these, nearer than any other: which is meant
            // depends on where the read is, and is not told.
            for (const auto* functions : locals) {
                ++local_extension_checks_;
                if (!step() || functions->contains(at)) {
                    return store_.unknown();
                }
            }
            continue;
        }
        const auto within = within_[at].klass;
        for (const auto& r : receivers) {
            // Seen here: declared in this class or one above it, the nearest
            // first (an override hides what it overrides). One declared in a
            // class below this one may be what `this` dispatches to.
            TermId best = kNoId;
            int nearest = -1;
            for (const auto& e : extensions_.find(r.key)->second) {
                if (within == kNoId || e.within == kNoId) {
                    if (within == kNoId && e.within == kNoId) {
                        return e.type;
                    }
                    continue;
                }
                if (const auto d = distance(within, e.within);
                    d >= 0 && (nearest < 0 || d < nearest)) {
                    nearest = d;
                    best = e.type;
                } else if (d < 0 && distance(e.within, within) > 0) {
                    return store_.unknown(); // an override below: dispatch decides
                }
            }
            if (best != kNoId) {
                return best;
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
