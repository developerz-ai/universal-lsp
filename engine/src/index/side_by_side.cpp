#include "index/side_by_side.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/index/symbol_parts.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::indexer {
namespace {

using analysis::extract::callable;
using analysis::extract::DefKind;
using analysis::extract::names_type;
using analysis::extract::names_value;
using analysis::extract::owns_members;

bool one_of(std::string_view language, std::initializer_list<std::string_view> languages) {
    return std::ranges::find(languages, language) != languages.end();
}

/// Of PHP or Ruby, which no variable and no method is called like.
bool is_constant(DefKind kind) {
    return kind == DefKind::constant || kind == DefKind::enum_member;
}

bool is_function(DefKind kind) {
    return callable(kind) || kind == DefKind::macro;
}

/// Whether a name of the one kind is none of the other, in one scope.
bool kinds_are_apart(std::string_view language, DefKind a, DefKind b) {
    if (speech(language) == speech("typescript")) {
        return !(names_value(a) && names_value(b)) && !(names_type(a) && names_type(b));
    }
    const auto type = [](DefKind kind) { return owns_members(kind); };
    const bool types = type(a) != type(b);
    const bool functions = is_function(a) != is_function(b);
    const bool constants = is_constant(a) != is_constant(b);
    if (language == "ruby") { // what begins with a capital: a class, a constant
        return (type(a) || is_constant(a)) != (type(b) || is_constant(b));
    }
    if (language == "rust") { // a field is read without the call that a method has
        return types || (functions && (a == DefKind::field || b == DefKind::field)) ||
               (a == DefKind::macro) != (b == DefKind::macro);
    }
    return (types && one_of(language, {"java", "php", "c", "kotlin", "haskell"})) ||
           (functions &&
            one_of(language, {"java", "php", "perl", "bash", "powershell", "elixir"})) ||
           (constants && language == "php");
}

/// Whether `of` is a struct of Rust whose name makes a value too, as a function does: `struct
/// Job(u32);`, `struct Job;`. Its file says no more than that no field of it has a name, as with
/// `struct Job {}`, which next to nobody writes.
bool makes_a_value(const DefinedIn& of) {
    const auto& defs = of.facts->defs;
    if (of.facts->language != "rust" || defs.kind[of.def] != DefKind::struct_) {
        return false;
    }
    const auto end = defs.range[of.def].bytes.end;
    for (auto d = of.def + 1; d < defs.size() && defs.range[d].bytes.begin < end; ++d) {
        if (defs.parent[d] == of.def && defs.kind[d] == DefKind::field) {
            return false;
        }
    }
    return true;
}

/// A function, a constant or a `static`: what has the name of a value and is no type.
bool is_value(DefKind kind) {
    return names_value(kind) && !owns_members(kind);
}

/// A method or a property of a type of Swift, where what the type has and what each value of it has
/// are two names. A bare call in a method means either before a function of the file.
bool is_member_of_swift(const DefinedIn& of) {
    const auto& defs = of.facts->defs;
    const auto around = defs.parent[of.def];
    const auto kind = defs.kind[of.def];
    return of.facts->language == "swift" && around != analysis::extract::kNone &&
           names_type(defs.kind[around]) &&
           (callable(kind) ||
            (analysis::extract::holds_value(kind) && kind != DefKind::enum_member));
}

bool is_static(const DefinedIn& of) {
    return (of.facts->defs.modifiers[of.def] & analysis::extract::modifier::static_) != 0;
}

/// The row of `of` in Arity, whose lists say how much it takes.
std::optional<std::size_t> counted(const DefinedIn& of) {
    const auto& arity = *of.facts->arity;
    const auto at = std::ranges::lower_bound(arity.function, of.def);
    return at == arity.function.end() || *at != of.def
               ? std::nullopt
               : std::optional(static_cast<std::size_t>(at - arity.function.begin()));
}

/// Whether both take the same, as far as their files say it.
bool take_alike(const DefinedIn& a, const DefinedIn& b) {
    const auto one = counted(a);
    const auto other = counted(b);
    if (one && other) {
        const auto& its = *a.facts->arity;
        const auto& theirs = *b.facts->arity;
        const auto types = its.types(*one);
        if ((its.most[*one] == 0 && theirs.most[*other] == 0) ||
            (types != analysis::extract::kUnknownParameters &&
             analysis::extract::cpp_alike(types, theirs.types(*other)))) {
            return true;
        }
    }
    const auto said = a.facts->parameters_of(a.def);
    return !said.empty() && said == b.facts->parameters_of(b.def);
}

/// Rust: whether what a type has itself takes every call of what a trait gives it. `till.open()`
/// tries the value, then `&` of it, then `&mut`, and with each the type's own first: of two that
/// take `self` alike it is never the trait's, and else what `till` is decides. One of a trait that
/// takes none is called by its path alone, where the type's own comes first as well.
bool wins_over_a_trait(const DefinedIn& own, const DefinedIn& of_a_trait) {
    const auto its = own.facts->parameters_of(own.def); // empty: not told, or not of every value
    const auto given = of_a_trait.facts->parameters_of(of_a_trait.def);
    return !its.empty() && (given == its || given == "()");
}

/// The fewest and the most arguments that `of` can be given; nothing where its file does not tell.
std::optional<analysis::extract::Takes> taken_by(const DefinedIn& of) {
    if (const auto takes = analysis::extract::takes_of(*of.facts, of.def)) {
        return takes;
    }
    const auto row = counted(of);
    const auto& arity = *of.facts->arity;
    return row ? std::optional(analysis::extract::Takes{arity.least[*row], arity.most[*row]})
               : std::nullopt;
}

/// Where the first type of `types`, which begins at `from` in a list like `(Map<K,V>,int)`, ends.
std::size_t type_end(std::string_view types, std::size_t from) {
    int depth = 0;
    for (std::size_t i = from; i < types.size(); ++i) {
        const char c = types[i];
        if (depth == 0 && (c == ',' || c == ')')) {
            return i;
        }
        depth += std::string_view("<([").find(c) != std::string_view::npos ? 1 : 0;
        depth -= std::string_view(">)]").find(c) != std::string_view::npos ? 1 : 0;
    }
    return types.size();
}

/// `(int)` of `(Till,int)`: what C#'s extension is called with.
std::string without_first(std::string_view types) {
    const auto end = types.empty() ? 0 : type_end(types, 1);
    return end == types.size() ? std::string(types)
                               : "(" + std::string(types.substr(types[end] == ',' ? end + 1 : end));
}

/// Values of the language itself, of which one kind is given where no other is: a text, `true`, a
/// number, which a character may pass for.
enum class Plain : std::uint8_t { no, text, truth, number };

Plain plain_type(std::string_view language, std::string_view type) {
    constexpr std::array<std::string_view, 3> truths{"boolean", "Boolean", "Bool"};
    constexpr std::array<std::string_view, 20> numbers{
        "byte",  "short",  "int",   "long",   "float",   "double", "char",
        "sbyte", "ushort", "uint",  "ulong",  "decimal", "Byte",   "Short",
        "Int",   "Long",   "Float", "Double", "Char",    "UInt"};
    if (type == "String" || type == "string") {
        return Plain::text;
    }
    if (language == "java" && !type.empty() && type.front() >= 'A' && type.front() <= 'Z') {
        return Plain::no; // `Integer` takes `null`, as `String` does
    }
    return type == "bool" || std::ranges::find(truths, type) != truths.end() ? Plain::truth
           : std::ranges::find(numbers, type) != numbers.end()               ? Plain::number
                                                                             : Plain::no;
}

/// Whether what the one takes as one of its first `count` arguments nobody can give the other:
/// `(int)` beside `(String)`. C++ makes a number of `true`, and a text of who knows what. `most`:
/// what both take at the most. Two that are given by name, in C# and Kotlin, are in any order.
bool take_others(const DefinedIn& a, const DefinedIn& b, std::uint32_t count, std::uint32_t most) {
    const auto& language = a.facts->language;
    const auto one = a.facts->parameters_of(a.def);
    const auto other = b.facts->parameters_of(b.def);
    if (!one_of(language, {"java", "csharp", "kotlin", "swift"}) || one.empty() || other.empty() ||
        (most > 1 && one_of(language, {"csharp", "kotlin"}))) {
        return false;
    }
    std::size_t i = 1;
    std::size_t k = 1;
    for (; count > 0 && i < one.size() && k < other.size(); --count) {
        const auto ends = type_end(one, i);
        const auto its = type_end(other, k);
        const auto left = plain_type(language, one.substr(i, ends - i));
        const auto right = plain_type(language, other.substr(k, its - k));
        if (left != Plain::no && right != Plain::no && left != right) {
            return true;
        }
        i = ends + 1;
        k = its + 1;
    }
    return false;
}

} // namespace

SideBySide side_by_side(const DefinedIn& a, const DefinedIn& b) {
    const auto& language = a.facts->language;
    const auto one = a.facts->defs.kind[a.def];
    const auto other = b.facts->defs.kind[b.def];
    if ((is_value(other) && makes_a_value(a)) || (is_value(one) && makes_a_value(b))) {
        return SideBySide::hidden;
    }
    // JavaScript's `static load()` is the class's, and `kit.load = () => 1` that object's.
    const bool script = speech(language) == speech("typescript");
    const bool swift = is_member_of_swift(a) && is_member_of_swift(b);
    const bool objects = (script || swift || language == "ruby") &&
                         (is_static(a) != is_static(b) ||
                          (script && analysis::extract::given_to(*a.facts, a.def) !=
                                         analysis::extract::given_to(*b.facts, b.def)));
    if (kinds_are_apart(language, one, other) || objects) {
        return SideBySide::apart;
    }
    if (analysis::extract::named_by_arity(language) && is_function(one)) { // `load/1`, `load/2`
        const auto takes = analysis::extract::takes_of(*a.facts, a.def);
        const auto others = analysis::extract::takes_of(*b.facts, b.def);
        if (!takes || !others) {
            return SideBySide::perhaps;
        }
        // `load(x, y \\ 1)` is `load/1` and `load/2`.
        return takes->least <= others->most && others->least <= takes->most ? SideBySide::hidden
                                                                            : SideBySide::apart;
    }
    if (callable(one) != callable(other) && language == "kotlin") {
        return SideBySide::perhaps; // a property may hold a function, and be called
    }
    if (!callable(one) || !callable(other) || one_meaning(language)) {
        return SideBySide::hidden;
    }
    const auto trait = a.facts->receiver_of(a.def); // of Rust
    const auto other_trait = b.facts->receiver_of(b.def);
    if (language == "rust" && trait.empty() != other_trait.empty()) {
        const bool wins = trait.empty() ? wins_over_a_trait(a, b) : wins_over_a_trait(b, a);
        return wins ? SideBySide::hidden : SideBySide::perhaps;
    }
    const bool traits = trait != other_trait;
    return !traits && (!overloads(language) || take_alike(a, b)) ? SideBySide::hidden
                                                                 : SideBySide::perhaps;
}

bool can_take(const DefinedIn& of, unsigned passed) {
    const auto takes = taken_by(of);
    return !takes || (takes->least <= passed && passed <= takes->most); // kAnyArity is most
}

std::optional<bool> may_take_one_call(const DefinedIn& a, const DefinedIn& b) {
    const auto side = side_by_side(a, b);
    if (side != SideBySide::perhaps) {
        return side == SideBySide::hidden;
    }
    const auto plain = [](const DefinedIn& of) {
        const auto& defs = of.facts->defs;
        return callable(defs.kind[of.def]) &&
               (defs.modifiers[of.def] & analysis::extract::modifier::receiver) == 0;
    };
    if (a.facts->language == "rust" || !plain(a) || !plain(b)) {
        return std::nullopt;
    }
    const auto one = taken_by(a);
    const auto other = taken_by(b);
    return !one || !other ||
           (one->least <= other->most && other->least <= one->most &&
            !take_others(a, b, std::max(one->least, other->least),
                         std::min(one->most, other->most)));
}

SideBySide beside_a_member(const DefinedIn& extension, const DefinedIn& member) {
    const auto kind = member.facts->defs.kind[member.def];
    if (names_type(kind)) {
        return SideBySide::apart;
    }
    const bool runs = callable(extension.facts->defs.kind[extension.def]);
    if (runs != callable(kind)) {
        return SideBySide::perhaps; // a property that may hold a function
    }
    const auto takes = extension.facts->parameters_of(extension.def);
    const bool alike =
        extension.facts->language == "csharp"
            ? !takes.empty() && without_first(takes) == member.facts->parameters_of(member.def)
            : take_alike(extension, member);
    return !runs || alike ? SideBySide::hidden : SideBySide::perhaps;
}

} // namespace ulsp::indexer
