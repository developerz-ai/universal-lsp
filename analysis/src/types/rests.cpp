// Which open members a type rests on (Doubts::members). `self.api.run()` is `Second.run` for
// as long as nobody else writes `api`: find_doubts() has compared what this file writes, and
// who writes it in another one only the resolver can tell. So a type goes to it with the
// names of those members in front (FileTypes::rests_on, extract::kHeld).
//
// It goes where a doubt goes (doubts.cpp): from a value to what holds it or is read of it.
#include "analysis/types/infer.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::types {
namespace {

class Rests {
public:
    Rests(Solver& solver, Style style)
        : solver_(solver), store_(solver.store()), doubts_(solver.doubts()), style_(style) {}

    void find() {
        std::erase_if(doubts_.members, [&](const OpenMember& m) {
            return doubts_.declared.contains(store_.term(m.slot).name) || !in_reach(m);
        });
        doubts_.rests.assign(store_.var_count(), 0);
        for (std::size_t i = 0; i < doubts_.members.size(); ++i) {
            (void)rest(doubts_.members[i].slot, bit(i));
        }
        // As in find_doubts(): mostly in the order of the text.
        constexpr int kFree = 2;
        bool more = true;
        for (int pass = 0; more; ++pass) {
            more = false;
            for (std::uint32_t i = 0; i < solver_.log().size(); ++i) {
                if (pass >= kFree && !solver_.spend()) {
                    return; // exhausted: every type is unknown
                }
                more = spread(i) || more;
            }
        }
    }

private:
    /// Another file may write it: not JavaScript's `#api`, nor Python's `__api` of a class.
    /// A method is not taken to change: Ruby's other members, a Lua table's function.
    bool in_reach(const OpenMember& m) const {
        const auto name = store_.name(m.name);
        switch (style_) {
        case Style::python:
            return m.klass == kNoId || !name.starts_with("__") || name.ends_with("__");
        case Style::ruby:
            return name.starts_with('@');
        case Style::lua:
            return store_.term(store_.shallow(m.slot)).kind != TermKind::function;
        default:
            return !name.starts_with('#');
        }
    }

    static std::uint64_t bit(std::size_t member) { return std::uint64_t{1} << (member % 64U); }

    std::uint64_t of(TermId t) const {
        const Term& term = store_.term(t);
        return term.kind == TermKind::var ? doubts_.rests[term.name] : 0;
    }

    bool rest(TermId holder, std::uint64_t on) {
        const Term& term = store_.term(holder);
        if (term.kind != TermKind::var ||
            (doubts_.rests[term.name] | on) == doubts_.rests[term.name]) {
            return false;
        }
        doubts_.rests[term.name] |= on;
        return true;
    }

    /// What the result of the call `c` rests on in the called function's own body.
    std::uint64_t given(const Constraint& c) {
        const auto it = doubts_.generalized.find(store_.shallow(c.a));
        if (it == doubts_.generalized.end()) {
            return 0;
        }
        const auto function = store_.shallow(it->second);
        return store_.term(function).kind == TermKind::function ? of(store_.args(function).back())
                                                                : 0;
    }

    /// `box.api` of `const box = { api: new Api() }`: no slot, and a member all the same.
    std::uint64_t entry(const Constraint& c) {
        if (store_.term(solver_.subject(c.a)).kind != TermKind::record) {
            return 0;
        }
        const auto [it, fresh] = entries_.try_emplace(c.member, doubts_.members.size());
        if (fresh) {
            doubts_.members.push_back({.slot = kNoId, .klass = kNoId, .name = c.member});
        }
        return bit(it->second);
    }

    bool spread(std::uint32_t index) {
        const Constraint& c = solver_.log()[index];
        const auto told = doubts_.told[index];
        switch (c.kind) {
        case ConstraintKind::equal:
            return rest(c.a, of(c.b));
        case ConstraintKind::flows:
            return false; // into what says its type itself
        case ConstraintKind::member_write:
            return told != kNoId && !doubts_.declared.contains(store_.term(told).name) &&
                   rest(told, of(c.b));
        case ConstraintKind::agree:
        case ConstraintKind::narrow:
        case ConstraintKind::member_read:
        case ConstraintKind::call:
        case ConstraintKind::construct:
        case ConstraintKind::await_:
        case ConstraintKind::element:
            break;
        }
        auto on = told == kNoId ? 0 : of(told);
        if (c.kind != ConstraintKind::agree) {
            on |= of(c.a);
        }
        if (c.kind == ConstraintKind::agree || c.kind == ConstraintKind::narrow) {
            for (const auto value : solver_.call_args().subspan(c.first, c.count)) {
                on |= of(value);
            }
        } else if (c.kind == ConstraintKind::call) {
            on |= given(c);
        } else if (c.kind == ConstraintKind::member_read) {
            on |= entry(c);
        }
        return rest(c.b, on);
    }

    Solver& solver_;
    TypeStore& store_;
    Doubts& doubts_;
    Style style_;
    FlatMap<Sym, std::size_t> entries_;
};

} // namespace

void find_rests(Solver& solver, Style style) {
    Rests(solver, style).find();
}

std::uint64_t FileTypes::rests(TermId type, int depth) const {
    constexpr int kDeepest = 8; // longer than any foreign path (Solver::foreign)
    std::uint64_t on = 0;
    if (const Term& term = store_.term(type); term.kind == TermKind::var && !rests_.empty()) {
        on = rests_[term.name];
        type = store_.shallow_const(type);
    }
    // `repo` of `self.far.repo`, `Api` of `Api | None`.
    if (const auto kind = store_.term(type).kind;
        depth < kDeepest && (kind == TermKind::foreign || kind == TermKind::union_)) {
        for (const auto part : store_.args(type)) {
            on |= rests(part, depth + 1);
        }
    }
    return on;
}

std::string FileTypes::rests_on(TermId type) const {
    const auto on = exhausted() ? 0 : rests(type, 0);
    std::vector<std::string> names;
    for (std::size_t i = 0; on != 0 && i < open_members_.size(); ++i) {
        const auto& m = open_members_[i];
        if ((on >> (i % 64U) & 1U) != 0) {
            std::string klass;
            if (m.klass != kNoId) {
                // A class in a function or another class: by its own name.
                const auto sym = solver_.is_self(m.klass) ? solver_.real(m.klass) : m.klass;
                klass = store_.is_scoped(sym) ? store_.display_name(sym) : path_name(sym);
                klass = klass.empty() ? "?" : klass;
            }
            names.push_back(klass + "." + std::string(store_.name(m.name)));
        }
    }
    std::ranges::sort(names);
    std::string out;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i == 0 || names[i] != names[i - 1]) {
            out += (out.empty() ? "" : ",") + names[i];
        }
    }
    return out;
}

} // namespace ulsp::analysis::types
