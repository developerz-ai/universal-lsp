#include "lsp/alike_defs.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/index/symbol_parts.hpp"
#include "index/name_kin.hpp"
#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"
#include "lsp/asked.hpp"
#include "lsp/ends.hpp"
#include "lsp/imported.hpp"
#include "lsp/owners.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::DefKind;
using analysis::extract::name_byte;
using analysis::extract::names_type;
using analysis::extract::Visibility;
namespace modifier = analysis::extract::modifier;

bool one_of(std::string_view language, const auto& languages) {
    return std::ranges::find(languages, language) != languages.end();
}

bool fixed(const Def& of) {
    return (of.facts->defs.modifiers[of.def] & modifier::static_) != 0;
}

bool hidden(const Def& of) {
    return of.facts->defs.visibility[of.def] == Visibility::private_;
}

/// Whether its package alone sees it: a method of Java that says nothing, but for an interface's.
bool of_its_package(const Def& of) {
    return of.language() == "java" && analysis::extract::callable(of.kind()) &&
           of.owner_kind != DefKind::interface &&
           of.facts->defs.visibility[of.def] == Visibility::unspecified;
}

/// Whether what is built on it has to have a `static` one of its own: `static abstract void Run();`
/// in an interface of C#.
bool asks_for_a_static_one(const Def& of) {
    return of.language() == "csharp" && of.owner_kind == DefKind::interface &&
           (of.facts->defs.modifiers[of.def] & (modifier::abstract_ | modifier::virtual_)) != 0;
}

/// Whether nothing is called `word` where C++ declares a parameter: the `int` of `unsigned int`.
bool part_of_a_type(std::string_view word) {
    constexpr std::array<std::string_view, 17> words{
        "auto", "bool", "char",  "char16_t", "char32_t", "char8_t", "const",    "double", "float",
        "int",  "long", "short", "signed",   "unsigned", "void",    "volatile", "wchar_t"};
    return one_of(word, words);
}

/// Whether `word` is no type by itself: that comes behind it, as in `const Till`.
bool before_a_type(std::string_view word) {
    constexpr std::array<std::string_view, 8> words{"class",  "const",    "enum",  "register",
                                                    "struct", "typename", "union", "volatile"};
    return one_of(word, words);
}

/// `parameter` without its name and its blanks: `int*` of `int *size`. It may have none:
/// `unsigned int`, `const Till`.
std::string type_of_parameter(std::string_view parameter) {
    std::string out;
    std::size_t last = 0; // where the last word begins
    bool typed = false;   // whether what stands before that is a type
    for (std::size_t i = 0; i < parameter.size(); ++i) {
        const char c = parameter[i];
        if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            continue;
        }
        if (!name_byte(c)) {
            typed = typed || c != ':';
            last = out.size() + 1; // no name, but for one that begins behind it
        } else if (i == 0 || !name_byte(parameter[i - 1])) {
            typed =
                typed || (last < out.size() && !before_a_type(std::string_view(out).substr(last)));
            last = out.size();
        }
        out.push_back(c);
    }
    const bool named = typed && last < out.size() && out[last - 1] != ':' &&
                       !part_of_a_type(std::string_view(out).substr(last));
    return named ? out.substr(0, last) : out;
}

/// What a declaration takes, as C++ tells functions of one name apart.
struct Written {
    std::vector<std::string> types; // of its parameters
    std::string_view behind;        // the text after their brackets
};

/// nullopt: it has no brackets.
std::optional<Written> written(std::string_view signature, std::string_view name) {
    const auto at = signature.find(name);
    const auto open = at == std::string_view::npos ? at : signature.find('(', at + name.size());
    if (open == std::string_view::npos) {
        return std::nullopt;
    }
    constexpr std::string_view kOpens = "(<[{";
    constexpr std::string_view kCloses = ")>]}";
    Written out;
    int depth = 0;
    std::size_t begin = open + 1;
    for (std::size_t i = begin; i < signature.size(); ++i) {
        const char c = signature[i];
        if (depth == 0 && (c == ',' || c == ')')) {
            const auto whole = signature.substr(begin, i - begin);
            auto type = type_of_parameter(whole.substr(0, whole.find('='))); // its default
            if (!type.empty() && type != "void") {
                out.types.push_back(std::move(type));
            }
            if (c == ')') {
                out.behind = signature.substr(i + 1);
                return out;
            }
            begin = i + 1;
            continue;
        }
        depth += kOpens.find(c) != std::string_view::npos ? 1 : 0;
        depth -= kCloses.find(c) != std::string_view::npos ? 1 : 0;
    }
    return std::nullopt;
}

/// What a member function of C++ says of the object that it is called on, `const` and `&`, behind
/// its parameters: it is another function without it, and overrides none that has it.
std::string on_what(std::string_view behind) {
    constexpr std::array<std::string_view, 4> words{"const", "volatile", "&&", "&"};
    std::string out;
    for (;;) {
        behind.remove_prefix(std::min(behind.find_first_not_of(' '), behind.size()));
        const auto said = std::ranges::find_if(
            words, [&](std::string_view word) { return behind.starts_with(word); });
        if (said == words.end()) {
            return out;
        }
        out.append(*said).push_back(' ');
        behind.remove_prefix(said->size());
    }
}

Fit parameters_alike(const Def& a, const Def& b) {
    const auto types = a.facts->parameters_of(a.def);
    if (!types.empty() && types == b.facts->parameters_of(b.def)) {
        return Fit::same;
    }
    const auto of_a = written(a.signature, a.symbol.name);
    const auto of_b = written(b.signature, b.symbol.name);
    if (!of_a || !of_b) {
        return of_a || of_b ? Fit::another : Fit::perhaps;
    }
    if (b.language() == "cpp" && on_what(of_a->behind) != on_what(of_b->behind)) {
        return Fit::another;
    }
    const auto& one = of_a->types;
    const auto& other = of_b->types;
    if (one == other || one.size() != other.size()) {
        return one == other ? Fit::same : Fit::another;
    }
    // Java has no other name for a type, but for `T` of a base, which is `String` in what is built
    // on it.
    const auto stands_for_any = [](const Def& of, std::string_view type) {
        return indexer::has_word(of.signature, type) &&
               of.owner_signature.find('<') != std::string::npos &&
               indexer::has_word(of.owner_signature, type);
    };
    for (std::size_t i = 0; b.language() == "java" && i < one.size(); ++i) {
        if (one[i] != other[i] && !stands_for_any(a, one[i]) && !stands_for_any(b, other[i])) {
            return Fit::another;
        }
    }
    return Fit::perhaps;
}

/// C#: whether one of the two, of types of which one is built on the other, may override the other
/// or implement it.
bool csharp_override(const Def& a, const Def& b) {
    const auto says = [](const Def& of, analysis::extract::Modifiers any) {
        return (of.facts->defs.modifiers[of.def] & any) != 0;
    };
    constexpr auto open = modifier::virtual_ | modifier::abstract_ | modifier::override_;
    return a.owner_kind == DefKind::interface || b.owner_kind == DefKind::interface ||
           (says(a, modifier::override_) && says(b, open)) ||
           (says(b, modifier::override_) && says(a, open));
}

/// Whether no other file sees it by its name: C's `static`, what an unnamed namespace has.
bool own_to_its_file(const Def& of) {
    return fixed(of) || of.facts->defs.visibility[of.def] == Visibility::file;
}

/// `Shape` of `const o: Shape = { area() {} }`, where a name says it; else "".
std::string_view written_for(const Def& of) {
    const auto type = script(of.language()) && of_unnamed_object(of) ? of.facts->receiver_of(of.def)
                                                                     : std::string_view{};
    return std::ranges::all_of(type, name_byte) ? type : std::string_view{};
}

/// The component of a Java record, which has a method of its name: `record Desk(int area)`.
bool component(const Def& of) {
    return of.language() == "java" && of.kind() == DefKind::field &&
           std::ranges::binary_search(of.facts->arity->function, of.def);
}

/// The type around `of`, or the one that stands before its name: `void Till::run() {}`,
/// `func (t *Till) Run() {}`. Of what the body of an enum's constant has it is the enum, of an
/// object that is written out the type that it is written for, and of a mixin's of Ruby the module.
std::optional<Symbol> owner_of(Service& service, const indexer::SnapshotPtr& snap, const Def& of,
                               const Asked* ask, const std::stop_token& stop) {
    const Symbol& symbol = of.symbol;
    const auto owns = [&](DefKind kind) {
        return names_type(kind) || (of.language() == "ruby" && kind == DefKind::module);
    };
    if (ask == nullptr) {
        const auto& t = snap->symbols();
        const Row its_enum = indexer::enum_around(t, symbol.row);
        const Row row = its_enum != kNoRow ? its_enum : t.parent[symbol.row];
        const auto kind = row == kNoRow ? std::nullopt : analysis::graph::def_kind(t.kind[row]);
        return kind && owns(*kind)
                   ? std::optional(symbol_for_row(service, symbol.folder, snap, row, true, stop))
                   : std::nullopt;
    }
    const auto& defs = of.facts->defs;
    const auto around = defs.parent[of.def];
    const auto parent = constant_around(of) != kNone ? defs.parent[around] : around;
    if (parent != kNone && owns(defs.kind[parent])) {
        return ask->symbol(parent, true, std::string(of.facts->str(defs.name[parent])));
    }
    if (const auto type = written_for(of); !type.empty()) {
        Owners owners(service, ask->view, ask->ctx, stop);
        const auto its = owners.named(type, owners.here());
        return its && names_type(its->kind()) ? std::optional(owners.symbol(*its)) : std::nullopt;
    }
    const auto own = of.facts->str(defs.name[of.def]);
    auto path = of.qualified();
    path.remove_suffix(path.ends_with(own) ? own.size() : path.size());
    while (!path.empty() && !name_byte(path.back())) {
        path.remove_suffix(1);
    }
    if (path.empty()) {
        return std::nullopt;
    }
    Owners owners(service, ask->view, ask->ctx, stop);
    const auto type = owners.named(path, owners.here());
    return type && names_type(type->kind()) ? std::optional(owners.symbol(*type)) : std::nullopt;
}

} // namespace

bool of_unnamed_object(const Def& of) {
    const auto& defs = of.facts->defs;
    const auto kind = of.kind();
    if (of.owner || (kind != DefKind::method && kind != DefKind::field)) {
        return false;
    }
    const auto parent = defs.parent[of.def];
    if (parent == kNone) { // Ruby's `def run` of no class is a method too, no object's
        const bool extends = of.language() == "swift"; // `extension Int: Shape`, of a library
        return extends || (of.language() != "ruby" && indexer::owner_part(of.qualified()).empty());
    }
    return analysis::extract::callable(defs.kind[parent]) || defs.kind[parent] == DefKind::field ||
           defs.kind[parent] == DefKind::constant || defs.kind[parent] == DefKind::variable;
}

std::uint32_t constant_around(const Def& of) {
    const auto& defs = of.facts->defs;
    const auto parent = defs.parent[of.def];
    return parent != kNone && defs.kind[parent] == DefKind::enum_member ? parent : kNone;
}

Fit weaker(Fit a, Fit b) {
    return std::max(a, b);
}

std::optional<Def> def_of(Service& service, Places& places, const indexer::SnapshotPtr& snap,
                          const Symbol& symbol, const std::stop_token& stop) {
    const auto at = place(places, symbol, stop);
    if (!at || at->facts == nullptr || at->def == kNone) {
        return std::nullopt;
    }
    Def out{symbol, at->facts, at->def, signature_of(*at), {}, std::nullopt, {}, std::nullopt};
    std::optional<Asked> ask; // about its document
    if (symbol.view) {
        const auto& path = symbol.view->path();
        const auto hit = path ? service.folders().locate(*path) : std::nullopt;
        out.path = hit ? hit->relative : std::string();
        ask.emplace(service, symbol.view,
                    Context{symbol.folder, out.path, snap,
                            snap ? snap->file_index(out.path) : std::nullopt},
                    stop);
    } else {
        out.path = snap->files()[snap->row_file(symbol.row)]->path;
    }
    const bool object = !written_for(out).empty();
    out.owner = owner_of(service, snap, out, ask ? &*ask : nullptr, stop);
    out.written_out = object && out.owner;
    const auto around = out.owner ? place(places, *out.owner, stop) : std::nullopt;
    if (around && around->facts != nullptr && around->def != kNone) {
        out.owner_signature = signature_of(*around);
        out.owner_kind = around->facts->defs.kind[around->def];
    }
    return out;
}

bool same_scope(const Def& a, const Def& b) {
    return a.symbol.view && a.symbol.view == b.symbol.view &&
           a.facts->defs.parent[a.def] == b.facts->defs.parent[b.def];
}

Fit in_one_type(const Def& a, const Def& b) {
    const auto language = b.language();
    if (indexer::one_meaning(language)) {
        return fixed(a) == fixed(b) ? Fit::same : Fit::another;
    }
    if (indexer::overloads(language)) {
        const auto alike = parameters_alike(a, b);
        if (alike == Fit::same) {
            return Fit::same;
        }
        // Where the facts have no parameters, a function typed above another of its name has the
        // place of that one (def_like): which of the two is the one that was indexed nobody tells.
        // C++ and Scala: they have how many it takes, and one type may be written in two ways.
        const bool told = !a.facts->called_with(a.def).empty() ||
                          (alike == Fit::another && told_by_what_it_takes(*a.facts, a.def));
        return told || a.symbol.view != b.symbol.view ? Fit::another : Fit::perhaps;
    }
    return a.facts->arguments_of(a.def) == b.facts->arguments_of(b.def) ? Fit::perhaps
                                                                        : Fit::another;
}

Fit overrides(const Def& a, const Def& b) {
    const auto language = b.language();
    constexpr std::array<std::string_view, 8> closed{"java",  "csharp", "kotlin",     "scala",
                                                     "swift", "php",    "typescript", "tsx"};
    if (fixed(a) != fixed(b) || (one_of(language, closed) && (hidden(a) || hidden(b)))) {
        return Fit::another;
    }
    constexpr std::array<std::string_view, 3> hiding{"java", "csharp", "cpp"};
    if (fixed(b) && one_of(language, hiding) && !asks_for_a_static_one(a) &&
        !asks_for_a_static_one(b)) {
        return Fit::another; // `static void run()` hides that of the base
    }
    if ((of_its_package(a) || of_its_package(b)) && a.facts->package != b.facts->package) {
        return Fit::another; // nothing of another package overrides it
    }
    if (language == "csharp" && !csharp_override(a, b)) {
        return Fit::another; // without the word it hides that of the base, `new` or not
    }
    const bool calls = analysis::extract::callable(a.kind());
    if (calls != analysis::extract::callable(b.kind())) {
        const Def& method = calls ? a : b;
        if (component(calls ? b : a)) {
            return method.facts->parameters_of(method.def) == "()" ? Fit::same : Fit::another;
        }
        // Scala's `case class Desk(area: Int)` is what `def area: Int` asks for.
        return indexer::overloads(language) && language != "scala" ? Fit::another : Fit::perhaps;
    }
    if (!calls) { // a field of Java hides the other's
        return language == "java" || language == "cpp" ? Fit::another : Fit::same;
    }
    return indexer::overloads(language) ? parameters_alike(a, b) : Fit::same;
}

Fit declared_twice(const Def& a, const Def& b, IncludedFiles& included) {
    const auto alike = a.qualified() != b.qualified() ? Fit::another
                       : b.language() == "c"          ? Fit::same
                                                      : parameters_alike(a, b);
    if (alike == Fit::another) {
        return alike;
    }
    const auto told =
        std::max(included.has(a.path, *a.facts, b.path), included.has(b.path, *b.facts, a.path));
    if (told == Includes::yes) {
        return alike;
    }
    // A header that neither includes may declare it for the linker, but no `static` one.
    const bool apart = told == Includes::no && (own_to_its_file(a) || own_to_its_file(b));
    return apart ? Fit::another : Fit::perhaps;
}

bool opened(std::string_view language) {
    constexpr std::array<std::string_view, 6> languages{"ruby", "csharp", "c",
                                                        "cpp",  "swift",  "objc"};
    return one_of(language, languages);
}

Fit fits_type(const Def& type, const Def& typed) {
    if (typed.symbol.row != kNoRow) {
        return Fit::another; // the index has said it
    }
    if (typed.owner && same_definition(*typed.owner, type.symbol)) {
        return analysis::extract::callable(typed.kind()) ? Fit::same : Fit::another;
    }
    if (same_scope(type, typed)) {
        return indexer::one_meaning(typed.language()) ? Fit::same : Fit::perhaps;
    }
    return opened(typed.language()) && typed.qualified() == type.qualified() &&
                   analysis::extract::names_type(typed.kind())
               ? Fit::perhaps
               : Fit::another;
}

} // namespace ulsp::lsp::detail
