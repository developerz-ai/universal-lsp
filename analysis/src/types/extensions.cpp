// What a member read gives when the type has no such member: an extension seen
// where it is read (Kotlin), what a scope function returns (`apply`), or a
// parameter of the class header (C#). And what a class has itself (Python).
#include "analysis/types/solver.hpp"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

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

int Solver::distance(Sym klass, Sym from) {
    // Breadth first, each base once: the first time `from` is met is at its
    // shortest distance, and shared bases cost no more than distinct ones.
    std::vector<Sym> layer{klass};
    FlatSet<Sym> seen;
    seen.insert(klass);
    for (int depth = 0; !layer.empty(); ++depth) {
        std::vector<Sym> next;
        for (const auto at : layer) {
            if (!step()) {
                return -1; // exhausted: the caller reads that and gives unknown
            }
            if (at == from) {
                return depth;
            }
            const auto* info = depth < kMaxBaseDepth ? find_class(at) : nullptr;
            if (info == nullptr) {
                continue;
            }
            for (const auto base : info->bases) {
                if (seen.insert(base).second) {
                    next.push_back(base);
                }
            }
        }
        layer = std::move(next);
    }
    return -1;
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
    // Ranked by receiver and scope only among extensions the call can take,
    // which a read cannot tell. One of another receiver seen beside it is an
    // overload: the call's arguments decide, by type, by name (`r.find(a = 1)`
    // takes `Base.find(a: Int)`, not `Repo.find(b: Int)`), by what has a default
    // or takes a vararg, and a read compares none of those. Of the same
    // receiver in another class, it is an override: the same function, unless
    // it takes other types (`Repo.find(n: Int)` beside `Repo.find()`).
    const auto chosen = [&](std::uint64_t key, TermId best) {
        const auto params = parameters(best);
        if (!params) {
            return store_.unknown();
        }
        std::vector<Sym> around;
        for (auto at = c.first;; at = within_[at].outer) {
            around.push_back(within_[at].klass);
            if (at == 0) {
                break;
            }
        }
        for (const auto& r : receivers) {
            for (const auto& e : extensions_.find(r.key)->second) {
                const bool seen = e.within == kNoId || std::ranges::any_of(around, [&](Sym w) {
                                      return w != kNoId && distance(w, e.within) >= 0;
                                  });
                if (exhausted_ || (seen && (r.key != key || parameters(e.type) != params))) {
                    return store_.unknown();
                }
            }
        }
        return best;
    };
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
                        return chosen(r.key, e.type);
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
                if (exhausted_) {
                    return store_.unknown();
                }
            }
            if (best != kNoId) {
                return chosen(r.key, best);
            }
        }
        if (at == 0) {
            return kNoId;
        }
    }
}

std::optional<std::vector<TermId>> Solver::parameters(TermId extension) const {
    const auto type = store_.shallow(extension);
    if (store_.term(type).kind != TermKind::function) {
        return std::nullopt;
    }
    const auto sig = store_.args(type);
    std::vector<TermId> out;
    for (auto it = sig.begin(); it + 1 < sig.end(); ++it) {
        out.push_back(store_.shallow(*it));
        if (store_.term(out.back()).kind == TermKind::var) {
            return std::nullopt; // not told: no two compare equal
        }
    }
    return out;
}

bool Solver::searched_whole() const {
    return std::ranges::all_of(searched_, [this](const auto& entry) {
        const auto* info = find_class(entry.first);
        return info != nullptr && (entry.second < kMaxBaseDepth || info->bases.empty());
    });
}

std::optional<bool> Solver::adds_member(Sym klass, Sym member, bool is_static) {
    const auto* info = find_class(klass);
    if (!builtins_.closed_classes || info == nullptr) {
        return true;
    }
    const auto& own = is_static ? info->statics : info->members;
    if (const auto s = own.find(member); s != own.end()) {
        if (final_ || !doubts_.below.contains(store_.term(s->second).name)) {
            return true;
        }
        wakeup_.touched_terms.push_back(s->second); // told when its type is read
        return std::nullopt;
    }
    bool local = false;
    Sym owner = kNoId;
    const bool inherited = find_member(klass, member, 0, local, owner) != kNoId;
    if (inherited && !is_static) {
        return false;
    }
    if (!final_) {
        return std::nullopt;
    }
    // One that nothing here declares, of a class that is here with all its bases, is kept.
    return is_static ? info->bases.empty() : searched_whole();
}

void Solver::read_missing(TermId object, const Constraint& c, std::uint32_t index) {
    if (const auto it = otherwise_.find(index);
        it != otherwise_.end() && !(it->second.called && builtins_.overloads)) {
        unify(c.b, it->second.called ? store_.function({}, it->second.type) : it->second.type,
              index);
        return;
    }
    read_elsewhere(object, c, index); // Kotlin: another file's extension may be the one
}

bool Solver::read_class_attribute(Sym klass, const Constraint& c, std::uint32_t index) {
    if (!final_) {
        return false; // a method further down may assign it
    }
    bool local = false;
    Sym owner = kNoId;
    const auto found = find_member(klass, c.member, 0, local, owner);
    if (found == kNoId) {
        return true;
    }
    // A base of another file may have it; and what an object is given, one here: the resolver says.
    if (owner == kNoId || classes_[owner].of_objects.contains(c.member)) {
        unify(c.b, foreign(foreign_class(klass), c.member), index);
    } else if (store_.term(store_.shallow(found)).kind != TermKind::function) {
        unify(c.b, found, index);
    }
    return true;
}

bool Solver::read_several(Sym owner, TermId on, TermId slot, const Constraint& c,
                          std::uint32_t index) {
    // `kit()` beside `kit(int)` are no one function, and which is meant is not told here: the
    // resolver, which sees what each gives, says it. Of a side that has one alone the slot is that.
    const auto* info = find_class(owner);
    const bool several =
        info != nullptr && store_.shallow(slot) == store_.unknown() &&
        (info->several.contains(c.member) || info->several_statics.contains(c.member));
    if (several) {
        read_elsewhere(on, c, index);
    }
    return several;
}

void Solver::read_elsewhere(TermId object, const Constraint& c, std::uint32_t index) {
    const auto it = otherwise_.find(index);
    if (it == otherwise_.end()) {
        const auto made = foreign(object, c.member);
        if (store_.name(c.member).ends_with(')')) { // `on(1)`, what a call of it takes second
            store_.passed().gives(made, index);
        }
        unify(c.b, made, index);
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
