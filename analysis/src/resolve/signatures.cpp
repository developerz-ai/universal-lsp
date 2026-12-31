#include "signatures.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "closed_sets.hpp"
#include "function_types.hpp"
#include "kotlin_lookup.hpp"
#include "lookup.hpp"
#include "overloads.hpp"
#include "python_uses.hpp"

#include <algorithm>
#include <charconv>
#include <system_error>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using graph::Provenance;

/// What stands before the next `mark` in `rest`, which is left with what is behind it.
std::string_view cut(std::string_view& rest, char mark) {
    const auto end = rest.find(mark);
    const auto out = rest.substr(0, end);
    rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
    return out;
}

/// Whether a file of `language` says of a call without marks that it passes nothing.
bool tells_calls(std::string_view language) {
    return language == "typescript" || language == "tsx";
}

/// The kind of value a mark tells: a text for `'row'`, `s` and `S`.
char kind_of(std::string_view mark) {
    switch (mark.empty() ? 'x' : mark.front()) {
    case '\'':
    case 'S':
        return 's';
    case '=':
    case 'N':
        return 'n';
    case 'B':
    case 't':
    case 'f':
        return 'b';
    case 'A':
        return 'a';
    case 'C':
        return 'c';
    case 'O':
        return 'o';
    default:
        return mark.empty() ? 'x' : mark.front();
    }
}

/// How many parameters `c2` has; none for `c`, of which more would have to be known.
std::optional<int> parameters_in(std::string_view function) {
    int count = 0;
    const auto digits = function.substr(1);
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), count);
    return error == std::errc{} ? std::optional(count) : std::nullopt;
}

/// Whether a value of the type `part`, one of several, takes `argument`.
Tri takes_one(std::string_view part, std::string_view argument) {
    const char given = kind_of(argument);
    if (part == "*") {
        return Tri::yes;
    }
    // Without `strictNullChecks` null is a value of every type.
    if (part == "." || given == 'x' || given == 'u') {
        return Tri::maybe;
    }
    // What only the type of a value says may be narrower by then than this file knows.
    const auto sure = argument.front() >= 'A' && argument.front() <= 'Z' ? Tri::maybe : Tri::yes;
    if (part == "o") {
        return given == 'o' || given == 'a' || given == 'c' ? sure : Tri::no;
    }
    if (part == "i" && argument == "N") {
        return Tri::maybe; // to the types `1n` is a number, as is what one makes: `2n * all`
    }
    if (given != kind_of(part)) {
        const bool built_on = argument == "O" && (part == "a" || part.front() == 'c');
        return built_on ? Tri::maybe : Tri::no; // `new Rows()`, a class that extends `Array`
    }
    if (part == argument) {
        return part == "a" || part == "c" ? Tri::maybe : Tri::yes; // of what, they do not say
    }
    if (given == 'c') {
        const auto has = parameters_in(argument);
        const auto takes = parameters_in(part);
        return !has || !takes ? Tri::maybe : *has <= *takes ? Tri::yes : Tri::no;
    }
    if (part == "s" || part == "n" || part == "b") {
        return sure;
    }
    // `'row'` and `'desk'`, `t` and `f`; a text that is not written out may be either.
    const bool written = argument.front() == '\'' || argument == "t" || argument == "f";
    return written ? Tri::no : Tri::maybe;
}

Tri takes(std::string_view type, std::string_view argument) {
    auto out = Tri::no;
    while (!type.empty() && out != Tri::yes) {
        out = tri_max(out, takes_one(cut(type, '|'), argument));
    }
    return out;
}

/// Whether a parameter of this type may be left out though nothing says so: one of `void`.
Tri left_out(std::string_view type) {
    auto out = Tri::no;
    while (!type.empty()) {
        const auto part = cut(type, '|');
        out = part == "u" || part == "." ? Tri::maybe : out;
    }
    return out;
}

/// Whether the compiler asks a signature that accepts `accepts` before those that are written above
/// it: one whose parameter is a value and nothing else, `'row'`, `1`, `true` or `null` (its
/// reorderCandidates). `null` is not told from `undefined`, for which it does not.
Tri asked_first(std::string_view accepts) {
    auto out = Tri::no;
    while (!accepts.empty()) {
        auto type = cut(accepts, ',');
        type.remove_prefix(type.starts_with('?') ? 1 : 0);
        const bool text = type.starts_with('\'') && type.find('|') == std::string_view::npos;
        const bool value = text || type == "=" || type == "t" || type == "f";
        out = tri_max(out, value ? Tri::yes : type == "u" ? Tri::maybe : Tri::no);
    }
    return out;
}

/// Whether a signature that accepts `accepts` takes the arguments `passed`.
Tri fits(std::string_view accepts, std::string_view passed) {
    auto out = Tri::yes;
    bool more = !passed.empty();
    while (!accepts.empty() && out != Tri::no) {
        auto type = cut(accepts, ',');
        if (type.starts_with(extract::kRestOf)) {
            type.remove_prefix(extract::kRestOf.size());
            if (type == extract::kNotTold) {
                return Tri::maybe;
            }
            while (more && out != Tri::no) {
                out = tri_min(out, takes(type, cut(passed, extract::kPasses)));
                more = !passed.empty();
            }
            return out;
        }
        const bool optional = type.starts_with('?');
        type.remove_prefix(optional ? 1 : 0);
        if (more) {
            out = tri_min(out, takes(type, cut(passed, extract::kPasses)));
            more = !passed.empty();
        } else if (!optional) {
            out = tri_min(out, left_out(type));
        }
    }
    return more ? Tri::no : out;
}

} // namespace

std::vector<Signatures::Signature> Signatures::as_asked(std::span<const SymRef> targets) const {
    std::vector<Signature> out;
    for (const auto target : targets) {
        const auto said = in_.rec(target.file).surface().called_with(target.def);
        const auto behind = said.find(extract::kAccepts);
        const auto accepts = behind == std::string_view::npos
                                 ? std::nullopt
                                 : std::optional(said.substr(behind + 1));
        out.push_back({target, accepts, accepts ? asked_first(*accepts) : Tri::maybe});
    }
    std::ranges::stable_partition(out, [](const Signature& s) { return s.first == Tri::yes; });
    return out;
}

void Signatures::of_one(std::span<const Signature> all, std::string_view passed,
                        std::vector<SymRef>& out) {
    const auto body = [&](const Signature& s) {
        return std::pair(s.of.file, in_.rec(s.of.file).surface().defs.parent[s.of.def]);
    };
    // Of two interfaces of one name the later one's come first.
    const bool in_order =
        std::ranges::all_of(all, [&](const Signature& s) { return body(s) == body(all.front()); });
    bool ended = false;
    for (const auto& each : all) {
        if (ended && each.first != Tri::maybe) {
            continue; // the compiler asks no further
        }
        in_.ws_.candidates_examined.step(); // of every way that a file calls it
        const auto fit = each.accepts ? fits(*each.accepts, passed) : Tri::maybe;
        if (fit != Tri::no && std::ranges::find(out, each.of) == out.end()) {
            out.push_back(each.of);
        }
        ended = ended || (fit == Tri::yes && in_order);
    }
}

std::vector<SymRef> Signatures::meant(std::span<const SymRef> targets,
                                      std::optional<std::string_view> passed) {
    std::vector<SymRef> seen;
    for (const auto target : targets) { // no call sees the function behind its signatures
        const auto& facts = in_.rec(target.file).surface();
        if (target.def == extract::kNone ||
            facts.parameters_of(target.def) != extract::kNothingCalls) {
            seen.push_back(target);
        }
    }
    std::ranges::stable_sort(seen, {}, &SymRef::def); // as they are written
    const bool told =
        passed && (!passed->empty() || (tells_calls(in_.self_.language) &&
                                        tells_calls(in_.rec(in_.ws_.speaker).language)));
    if (!told || std::ranges::any_of(seen, [](SymRef t) { return t.def == extract::kNone; })) {
        return seen;
    }
    std::vector<SymRef> out;
    const auto all = as_asked(seen);
    auto rest = *passed;
    do {
        of_one(all, cut(rest, extract::kOrPasses), out);
    } while (!rest.empty());
    return out;
}

bool Signatures::script(SymRef target) const {
    return in_.ws_.languages.family(in_.rec(target.file).language) == "javascript";
}

bool Signatures::holds_function(SymRef target) const {
    const auto& defs = in_.rec(target.file).surface().defs;
    return script(target) && (!extract::callable(defs.kind[target.def]) ||
                              (defs.modifiers[target.def] & extract::modifier::getter) != 0);
}

bool Signatures::several(const Outcome& callee) const {
    return callee.kind == Outcome::Kind::candidates && !callee.in_doubt &&
           (callee.closed || callee.alone == Provenance::resolved) &&
           ClosedSets::one_name(in_, callee.targets);
}

std::vector<SymRef> Signatures::can_mean(std::span<const SymRef> targets,
                                         std::optional<std::string_view> passed, const TypeIn* on) {
    auto all = Overloads(in_, Overloads::Passed::untold).with_inherited(targets);
    if (all.size() < 2) {
        return all;
    }
    if (on != nullptr) {
        // `Use.kit()` is none of an object's, and TypeScript's `use.kit()` none of the class.
        std::erase_if(all, [&](SymRef t) {
            const auto& there = in_.rec(t.file);
            const bool shared = t.def != extract::kNone && there.is_static(t.def);
            return t.def != extract::kNone && marks_statics(there.language) &&
                   extract::is_member(there.surface(), t.def) &&
                   (on->itself ? !shared : shared && script(t));
        });
    }
    return meant(all, passed);
}

std::optional<TypeIn> Signatures::given(std::span<const SymRef> targets,
                                        std::optional<std::string_view> passed, const TypeIn* on) {
    const auto all = in_own_order(in_.ws_, can_mean(targets, passed, on));
    constexpr int kDeepest = 2; // what one gives may be what one of several others gives
    if (all.size() > 1 && in_.walks_ > kDeepest) {
        return std::nullopt;
    }
    std::optional<TypeIn> out;
    std::string_view told; // what the first says it gives: alike beside it, that is one type
    for (const auto target : all) {
        if (target.def == extract::kNone || (all.size() > 1 && holds_function(target))) {
            return std::nullopt;
        }
        const auto& facts = in_.rec(target.file).surface();
        const auto said = facts.str(facts.defs.type[target.def]);
        const auto front = all.front();
        if (out && !said.empty() && said == told && front.file == target.file &&
            facts.defs.parent[front.def] == facts.defs.parent[target.def] &&
            said.find(extract::kInPlace) == std::string_view::npos) {
            continue;
        }
        auto type = in_.type_of(target, on);
        if (type && out) {
            type = FunctionTypes(in_).same(*out, *type);
        }
        if (!type) {
            return std::nullopt;
        }
        out = type;
        told = target == front ? said : told;
    }
    return out;
}

std::optional<TypeIn> Signatures::given_bare(const Outcome& callee, std::string_view call,
                                             std::uint32_t enclosing) {
    const auto [name, passed] = extract::called(call);
    const bool one = callee.certain() && callee.provenance == Provenance::resolved;
    if (in_.self_.language == "python" || name.starts_with(extract::kProvidedType)) {
        // Two of a name are no overloads.
        return one ? PythonUses(in_).given_by(callee.targets.front()) : std::nullopt;
    }
    if (callee.targets.empty() || (!one && !several(callee))) {
        return std::nullopt;
    }
    if (in_.self_.language != "kotlin") {
        return given(callee.targets, passed);
    }
    auto all = callee.targets;
    if (const auto nearest = callee.targets.front();
        nearest.def != extract::kNone &&
        extract::is_member(in_.rec(nearest.file).surface(), nearest.def)) {
        const auto outside = in_.by_name(name, extract::RefContext::call, extract::kNone);
        if (outside.kind == Outcome::Kind::external || outside.kind == Outcome::Kind::over_cap) {
            return std::nullopt; // an import of what is not here, or too many to say
        }
        if (!outside.in_doubt) { // else what has the name, and is seen from here by nothing
            all.insert(all.end(), outside.targets.begin(), outside.targets.end());
        }
    }
    std::vector<SymRef> those;
    for (const auto t : in_own_order(in_.ws_, std::move(all))) {
        const bool extends =
            t.def != extract::kNone &&
            (in_.rec(t.file).surface().defs.modifiers[t.def] & extract::modifier::receiver) != 0;
        const auto around =
            extends ? in_.kotlin().extends_what_is_around(t, enclosing) : std::optional(true);
        if (!around) {
            return std::nullopt; // what it is called on may have one of its own
        }
        if (*around) {
            those.push_back(t);
        }
    }
    return given(those, passed);
}

} // namespace ulsp::analysis::resolve
