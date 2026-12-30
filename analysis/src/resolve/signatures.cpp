#include "signatures.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "function_types.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <charconv>
#include <system_error>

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

void Signatures::of_one(std::span<const SymRef> targets, std::string_view passed,
                        std::vector<SymRef>& out) {
    const auto body = [&](SymRef t) {
        return std::pair(t.file, in_.rec(t.file).surface().defs.parent[t.def]);
    };
    // Of two interfaces of one name the later one's come first.
    const bool in_order =
        std::ranges::all_of(targets, [&](SymRef t) { return body(t) == body(targets.front()); });
    for (const auto target : targets) {
        in_.ws_.candidates_examined.step(); // of every way that a file calls it
        const auto said = in_.rec(target.file).surface().called_with(target.def);
        const auto behind = said.find(extract::kAccepts);
        const auto fit =
            behind == std::string_view::npos ? Tri::maybe : fits(said.substr(behind + 1), passed);
        if (fit != Tri::no && std::ranges::find(out, target) == out.end()) {
            out.push_back(target);
        }
        if (fit == Tri::yes && in_order) {
            return; // the compiler asks no further
        }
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
    auto rest = *passed;
    do {
        of_one(seen, cut(rest, extract::kOrPasses), out);
    } while (!rest.empty());
    return out;
}

std::optional<TypeIn> Signatures::given(const Outcome& callee,
                                        std::optional<std::string_view> passed, const TypeIn* on) {
    if (callee.certain()) {
        return callee.provenance == Provenance::resolved ? in_.type_of(callee.targets.front(), on)
                                                         : std::nullopt;
    }
    constexpr int kDeepest = 2; // what one gives may be what one of several others gives
    if (!callee.closed || callee.targets.empty() || in_.walks_ > kDeepest) {
        return std::nullopt;
    }
    std::vector<SymRef> targets;
    for (const auto target : callee.targets) {
        const auto& record = in_.rec(target.file);
        const auto& defs = record.surface().defs;
        if (target.def == extract::kNone || !extract::callable(defs.kind[target.def]) ||
            in_.ws_.languages.family(record.language) != "javascript" ||
            (defs.modifiers[target.def] & extract::modifier::getter) != 0) {
            return std::nullopt;
        }
        // `find` of the class, beside that of its instances.
        if (on == nullptr || !extract::is_member(record.surface(), target.def) ||
            record.is_static(target.def) == on->itself) {
            targets.push_back(target);
        }
    }
    std::optional<TypeIn> out;
    std::string_view told; // the types that are written alike in one place are one
    const auto may = meant(targets, passed);
    for (const auto target : may) {
        const auto& facts = in_.rec(target.file).surface();
        const auto said = facts.str(facts.defs.type[target.def]);
        if (said.empty()) {
            return std::nullopt;
        }
        const auto front = may.front();
        if (out && said == told && front.file == target.file &&
            facts.defs.parent[front.def] == facts.defs.parent[target.def] &&
            said.find(extract::kInPlace) == std::string_view::npos) {
            continue;
        }
        const auto type = in_.type_of(target, on);
        const auto both = !type ? std::nullopt : out ? FunctionTypes(in_).same(*out, *type) : type;
        if (!both) {
            return std::nullopt;
        }
        out = both;
        told = target == front ? said : told;
    }
    return out;
}

} // namespace ulsp::analysis::resolve
