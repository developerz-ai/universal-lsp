// What a solved type is worth (doubts.hpp): a value that nothing types, a parameter any call
// may give anything, an undeclared member written two ways. Unification typed each by what
// it was equated with; from here on it has no type, nor has what holds it or is read of it.
//
// The solver is left as it is: a doubt marks variables, and zonk() answers for them. So what
// a doubtful value was equated with keeps its own type (`repo = Repo(); f(repo)`).
//
// The same walk finds which open members a type rests on (Doubts::members). `self.api.run()`
// is `Second.run` for as long as nobody else writes `api`: this file's own writes are compared
// here, and who writes it in another one only the resolver can tell. So a type goes to it with
// the names of those members in front (FileTypes::rests_on, extract::kHeld).
#include "analysis/types/rules.hpp"
#include "analysis/types/solver.hpp"

#include <algorithm>
#include <iterator>
#include <span>
#include <utility>

namespace ulsp::analysis::types {

void Solver::open_parameter(TermId parameter) {
    if (doubts_.dynamic) {
        doubts_.open.push_back(store_.term(parameter).name);
    }
}

void Solver::declare_member(TermId slot) {
    if (doubts_.dynamic && store_.term(slot).kind == TermKind::var) {
        doubts_.declared.insert(store_.term(slot).name);
    }
}

void Solver::same_parameter(TermId a, TermId b) {
    const Term& p = store_.term(a);
    const Term& q = store_.term(b);
    if (p.kind == TermKind::var) {
        doubts_.wanted.emplace(p.name, q.kind == TermKind::var ? q.name : kNoId);
    }
    if (q.kind == TermKind::var) {
        doubts_.wanted.emplace(q.name, p.kind == TermKind::var ? p.name : kNoId);
    }
}

/// Marks go from a value to what holds it or is read of it, never back.
class Solver::DoubtWalk {
public:
    DoubtWalk(Solver& solver, Style style)
        : solver_(solver), store_(solver.store_), doubts_(solver.doubts_), style_(style) {}

    void run() {
        doubts_.found.assign(store_.var_count(), 0);
        doubts_.rests.assign(doubts_.open_members ? store_.var_count() : 0, 0);
        for (const auto v : solver_.widened_) {
            doubts_.widened.insert(store_.find(v));
        }
        doubt_parameters();
        doubt_lists();
        if (doubts_.open_members) {
            rest_on_members();
        }
        // The log is in the order of the text, so what a value is worth is mostly known before
        // what holds it is reached: one pass, and no other. A chain the other way round takes
        // one for each link: those are paid for.
        constexpr int kFree = 2;
        late_ = true;
        for (int pass = 0; late_; ++pass) {
            late_ = false;
            for (const auto& [element, own] : doubts_.parts) {
                auto worth = of(element); // and what the function put there since
                worth.doubtful = worth.doubtful || store_.shallow(element) == store_.unknown();
                give(own, worth);
            }
            for (std::uint32_t i = 0; i < solver_.log_.size(); ++i) {
                if (pass >= kFree && !solver_.step()) {
                    return; // exhausted: every type is unknown
                }
                spread(i);
            }
        }
    }

private:
    struct Worth {
        bool doubtful = false;
        std::uint64_t rests = 0;

        void add(Worth other) {
            doubtful = doubtful || other.doubtful;
            rests |= other.rests;
        }
    };

    static std::uint64_t bit(std::size_t member) { return std::uint64_t{1} << (member % 64U); }

    Worth of(TermId t) {
        const Term& term = store_.term(t);
        if (term.kind != TermKind::var) {
            return {};
        }
        auto& found = doubts_.found[term.name];
        found |= Doubts::kRead;
        return {.doubtful = (found & Doubts::kDoubtful) != 0,
                .rests = doubts_.rests.empty() ? 0 : doubts_.rests[term.name]};
    }

    void give(TermId holder, Worth worth) {
        const Term& term = store_.term(holder);
        if (term.kind != TermKind::var || (!worth.doubtful && worth.rests == 0)) {
            return;
        }
        auto& found = doubts_.found[term.name];
        bool more = worth.doubtful && (found & Doubts::kDoubtful) == 0;
        if (more) {
            found |= Doubts::kDoubtful;
        }
        if (worth.rests != 0) {
            auto& rests = doubts_.rests[term.name];
            more = more || (worth.rests & ~rests) != 0;
            rests |= worth.rests;
        }
        // Whoever read it before this has to read it again.
        late_ = late_ || (more && (found & Doubts::kRead) != 0);
    }

    void doubt_parameters() {
        std::ranges::copy_if(doubts_.bare, std::back_inserter(doubts_.open),
                             [&](VarId member) { return !doubts_.written.contains(member); });
        if (doubts_.wanted.empty()) {
            for (const auto parameter : doubts_.open) {
                doubts_.found[parameter] = Doubts::kDoubtful;
            }
            return;
        }
        const FlatSet<VarId> open(doubts_.open.begin(), doubts_.open.end());
        for (const auto parameter : doubts_.open) {
            // A function handed to where its parameters are declared is given those.
            const auto met = doubts_.wanted.find(parameter);
            if (met == doubts_.wanted.end() || open.contains(met->second)) {
                doubts_.found[parameter] = Doubts::kDoubtful;
            }
        }
    }

    void doubt_lists() {
        for (auto list : doubts_.elements.empty() ? std::vector<TermId>{} : doubts_.handed) {
            list = store_.shallow(list);
            while (store_.term(list).kind == TermKind::nominal &&
                   store_.term(list).name == solver_.builtins_.array &&
                   !store_.args(list).empty()) {
                const auto element = store_.args(list).front();
                const Term& held = store_.term(element);
                if (held.kind == TermKind::var && doubts_.elements.contains(held.name)) {
                    if (solver_.doubtful(element)) {
                        break; // seen, with all that is in it
                    }
                    doubts_.found[held.name] = Doubts::kDoubtful;
                }
                list = store_.shallow(element);
            }
        }
    }

    void rest_on_members() {
        std::erase_if(doubts_.members, [&](const OpenMember& m) {
            if (!in_reach(m)) {
                closed_.push_back(m);
                return true;
            }
            return doubts_.declared.contains(store_.term(m.slot).name);
        });
        for (std::size_t i = 0; i < doubts_.members.size(); ++i) {
            give(doubts_.members[i].slot, {.doubtful = false, .rests = bit(i)});
        }
        // `box.api` of `const box = { api: new Api() }`: no slot, and a member all the same.
        std::ranges::sort(doubts_.entries);
        const auto again = std::ranges::unique(doubts_.entries);
        doubts_.entries.erase(again.begin(), again.end());
        FlatMap<Sym, std::size_t> entries;
        for (const auto i : doubts_.entries) {
            const Constraint& c = solver_.log_[i];
            if (store_.term(solver_.subject(c.a)).kind != TermKind::record) {
                continue;
            }
            const auto [it, fresh] = entries.try_emplace(c.member, doubts_.members.size());
            if (fresh) {
                doubts_.members.push_back({.slot = kNoId, .klass = kNoId, .name = c.member});
            }
            give(c.b, {.doubtful = false, .rests = bit(it->second)});
        }
    }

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

    /// The members of this file called `name`, whoever's they are. Few files ask.
    auto slots(Sym name) {
        if (by_name_.empty()) {
            for (const auto& list : {std::span(doubts_.members), std::span(closed_)}) {
                std::ranges::copy_if(list, std::back_inserter(by_name_),
                                     [](const OpenMember& m) { return m.slot != kNoId; });
            }
            std::ranges::sort(by_name_, {},
                              [](const OpenMember& m) { return std::pair(m.name, m.slot); });
        }
        return std::ranges::equal_range(by_name_, name, {}, &OpenMember::name);
    }

    /// `value`, written to a member that holds `slot`, says nothing else of it.
    bool agrees(TermId value, bool doubtful, TermId slot) {
        const auto held = [&](TermId t) { // Python: a Repo of `Repo() if on else None`
            const auto s = style_ == Style::python ? solver_.subject(t) : store_.unknown();
            return s == store_.unknown() ? store_.shallow(t) : s;
        };
        const auto v = held(value);
        if (solver_.null_like(v)) {
            return true; // `self.repo = None` when it is closed
        }
        return !doubtful && alike(v, held(slot));
    }

    /// Both are of one class, or one type.
    bool alike(TermId x, TermId y) const {
        const Term& a = store_.term(x);
        const Term& b = store_.term(y);
        return x == y || solver_.same_class(x, y) ||
               (a.kind == TermKind::nominal && b.kind == a.kind &&
                solver_.real(a.name) == solver_.real(b.name));
    }

    /// Python: what `value` was when the constraint `c` read it is not all that it came to be:
    /// None, and then a function further down gives it a Repo (Solver::beside_none).
    bool outgrown(const Constraint& c, TermId value) {
        const auto told = store_.shallow(c.b);
        const auto now = store_.shallow(value);
        const auto covers = [&](TermId t, TermId m) {
            return t == store_.unknown() || alike(m, t) || solver_.same_shape(m, t);
        };
        const auto alone = [&](TermId t) { return store_.term(t).kind != TermKind::union_; };
        if (alone(told) && alone(now)) { // nearly each: no lists for it
            return !solver_.null_like(now) && !solver_.never(now) &&
                   (solver_.null_like(told) || !covers(told, now));
        }
        const auto before = solver_.parts(told).rest;
        return std::ranges::any_of(solver_.parts(now).rest, [&](TermId m) {
            return !solver_.never(m) &&
                   std::ranges::none_of(before, [&](TermId t) { return covers(t, m); });
        });
    }

    void write(const Constraint& c, TermId told) {
        const auto worth = of(c.b);
        const auto wrote = [&](TermId slot, std::uint64_t rests) {
            if (!doubts_.declared.contains(store_.term(slot).name)) {
                give(slot, {.doubtful = doubts_.dynamic && !solver_.doubtful(slot) &&
                                        !agrees(c.b, worth.doubtful, slot),
                            .rests = rests});
            }
        };
        if (told != kNoId) {
            wrote(told, worth.rests);
            return;
        }
        // `def put(box): box.api = First()`: an object of any class here that has an `api`.
        if (const auto on = store_.term(solver_.subject(c.a)).kind;
            doubts_.dynamic && on != TermKind::nominal && on != TermKind::statics) {
            // Nor is it the module, if nothing says so (resolve/member_writes.cpp, Imported).
            const bool object =
                style_ == Style::python && (on == TermKind::var || on == TermKind::unknown);
            for (const auto& m : slots(c.member)) {
                if (!object || m.klass != kNoId) {
                    wrote(m.slot, 0);
                }
            }
        }
    }

    /// What the result of the call `c` is worth in the called function's own body.
    Worth given(const Constraint& c) {
        const auto it = doubts_.generalized.find(store_.shallow(c.a));
        if (it == doubts_.generalized.end()) {
            return {}; // what it gave is its own result (Doubts::told)
        }
        const auto function = store_.shallow(it->second);
        if (store_.term(function).kind != TermKind::function) {
            return {};
        }
        const auto result = store_.args(function).back();
        auto worth = of(result);
        const auto held = store_.shallow(result); // an async one: `Promise<...>` of it
        if (store_.term(held).kind == TermKind::nominal &&
            store_.term(held).name == solver_.builtins_.promise) {
            for (const auto t : store_.args(held)) {
                worth.doubtful = of(t).doubtful || worth.doubtful;
            }
        }
        return worth;
    }

    /// What the call or read `index` was told is not what that came to be: another `return` of
    /// the function says otherwise; or it gives `self` or an object of its class, and is asked of
    /// one of a class below.
    bool outdated(std::uint32_t index, TermId told) {
        const Term held = store_.term(told);
        const Term got = store_.term(solver_.log_[index].b);
        if (held.kind != TermKind::var ||
            (got.kind == TermKind::var && store_.find(got.name) == store_.find(held.name))) {
            return false; // no copy
        }
        const Term now = store_.term(store_.shallow(told));
        const auto on = solver_.receivers_.find(index);
        if (now.kind != TermKind::nominal || on == solver_.receivers_.end() ||
            !doubts_.widened.contains(store_.find(held.name))) {
            return now.kind == TermKind::unknown;
        }
        const Term& object = store_.term(solver_.subject(on->second));
        return object.kind != TermKind::nominal ||
               solver_.real(object.name) != solver_.real(now.name);
    }

    void spread(std::uint32_t index) {
        const Constraint& c = solver_.log_[index];
        switch (c.kind) {
        case ConstraintKind::equal: // a holds b (every Generator::equal is written so)
            give(c.a, of(c.b));
            return;
        case ConstraintKind::flows:
            return; // into what is declared, or a parameter: that says its type itself
        case ConstraintKind::member_write:
            write(c, doubts_.told[index]);
            return;
        case ConstraintKind::agree:
        case ConstraintKind::narrow:
        case ConstraintKind::member_read:
        case ConstraintKind::call:
        case ConstraintKind::construct:
        case ConstraintKind::await_:
        case ConstraintKind::element:
        case ConstraintKind::unwrap:
            break;
        }
        const auto told = doubts_.told[index];
        auto worth = told == kNoId || outdated(index, told) ? Worth{.doubtful = true} : of(told);
        if (c.kind != ConstraintKind::agree) {
            worth.add(of(c.a));
        }
        // Only these two have a list there: `first` of another kind may lie behind all of them.
        if (c.kind == ConstraintKind::agree || c.kind == ConstraintKind::narrow) {
            for (const auto value :
                 std::span<const TermId>(solver_.call_args_).subspan(c.first, c.count)) {
                const auto left = left_.find(value);
                const auto read = left == left_.end() ? value : left->second;
                worth.add(of(read));
                worth.doubtful =
                    worth.doubtful || (style_ == Style::python && c.kind == ConstraintKind::agree &&
                                       outgrown(c, read));
            }
            if (style_ == Style::python && c.kind == ConstraintKind::narrow && !worth.doubtful &&
                static_cast<Narrow>(c.member) == Narrow::present && outgrown(c, c.a)) {
                left_.insert_or_assign(c.b, c.a);
                worth.doubtful = true;
            }
        } else if (c.kind == ConstraintKind::call) {
            worth.add(given(c));
        }
        give(c.b, worth);
    }

    Solver& solver_;
    TypeStore& store_;
    Doubts& doubts_;
    Style style_;
    /// Members that no other file can write (in_reach).
    std::vector<OpenMember> closed_;
    std::vector<OpenMember> by_name_;
    /// Python: the left of an `or`, less than what it was read of came to be -> that. The two agree
    /// all the same where the right is of its class: `self.api or Api()`.
    FlatMap<TermId, TermId> left_;
    /// A variable was marked after it had been read.
    bool late_ = false;
};

void Solver::find_doubts(Style style) {
    zonked_.clear();
    DoubtWalk(*this, style).run();
}

} // namespace ulsp::analysis::types
