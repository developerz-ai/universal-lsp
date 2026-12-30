#include "lsp/alike_defs.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/index/symbol_parts.hpp"
#include "index/name_syntax.hpp"
#include "lsp/ends.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::name_byte;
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

/// `parameter` without its name and its blanks: `int*` of `int *size`.
std::string type_of_parameter(std::string_view parameter) {
    std::string out;
    std::size_t last = 0; // where the last word begins
    for (std::size_t i = 0; i < parameter.size(); ++i) {
        const char c = parameter[i];
        if (std::isspace(static_cast<unsigned char>(c)) != 0) {
            continue;
        }
        if (!name_byte(c)) {
            last = out.size() + 1; // no name, but for one that begins behind it
        } else if (i == 0 || !name_byte(parameter[i - 1])) {
            last = out.size();
        }
        out.push_back(c);
    }
    const bool named = last > 0 && last < out.size() && out[last - 1] != ':';
    return named ? out.substr(0, last) : out;
}

/// The types that a declaration's parameters have, as C++ tells functions of one name apart.
/// nullopt: it has no brackets.
std::optional<std::vector<std::string>> parameter_types(std::string_view signature,
                                                        std::string_view name) {
    const auto at = signature.find(name);
    const auto open = at == std::string_view::npos ? at : signature.find('(', at + name.size());
    if (open == std::string_view::npos) {
        return std::nullopt;
    }
    constexpr std::string_view kOpens = "(<[{";
    constexpr std::string_view kCloses = ")>]}";
    std::vector<std::string> out;
    int depth = 0;
    std::size_t begin = open + 1;
    for (std::size_t i = begin; i < signature.size(); ++i) {
        const char c = signature[i];
        if (depth == 0 && (c == ',' || c == ')')) {
            const auto whole = signature.substr(begin, i - begin);
            auto type = type_of_parameter(whole.substr(0, whole.find('='))); // its default
            if (!type.empty() && type != "void") {
                out.push_back(std::move(type));
            }
            if (c == ')') {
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

Fit parameters_alike(const Def& a, const Def& b) {
    const auto types = a.facts->parameters_of(a.def);
    if (!types.empty() && types == b.facts->parameters_of(b.def)) {
        return Fit::same;
    }
    const auto one = parameter_types(a.signature, a.symbol.name);
    const auto other = parameter_types(b.signature, b.symbol.name);
    if (!one || !other) {
        return one || other ? Fit::another : Fit::perhaps;
    }
    if (*one == *other || one->size() != other->size()) {
        return *one == *other ? Fit::same : Fit::another;
    }
    // Java has no other name for a type, but for `T` of a base, which is `String` in what is built
    // on it.
    const auto stands_for_any = [](const Def& of, std::string_view type) {
        return indexer::has_word(of.signature, type) &&
               of.owner_signature.find('<') != std::string::npos &&
               indexer::has_word(of.owner_signature, type);
    };
    for (std::size_t i = 0; b.language() == "java" && i < one->size(); ++i) {
        if ((*one)[i] != (*other)[i] && !stands_for_any(a, (*one)[i]) &&
            !stands_for_any(b, (*other)[i])) {
            return Fit::another;
        }
    }
    return Fit::perhaps;
}

/// Whether the file of `in` includes that of `what`.
bool includes(const Def& in, const Def& what) {
    const std::string_view path = what.path;
    const auto file = path.substr(path.rfind('/') + 1); // npos + 1 is 0
    return std::ranges::any_of(in.facts->imports.spec, [&](const auto& spec) {
        const auto named = in.facts->str(spec);
        return named.substr(named.rfind('/') + 1) == file;
    });
}

} // namespace

Fit weaker(Fit a, Fit b) {
    return std::max(a, b);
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
        if (parameters_alike(a, b) == Fit::same) {
            return Fit::same;
        }
        // Where the facts have no parameters, a function typed above another of its name has the
        // place of that one (def_like): which of the two is the one that was indexed nobody tells.
        const bool told = !a.facts->called_with(a.def).empty();
        return told || a.symbol.view != b.symbol.view ? Fit::another : Fit::perhaps;
    }
    return a.facts->arguments_of(a.def) == b.facts->arguments_of(b.def) ? Fit::perhaps
                                                                        : Fit::another;
}

Fit overrides(const Def& a, const Def& b) {
    const auto language = b.language();
    constexpr std::array<std::string_view, 6> closed{"java",  "csharp", "kotlin",
                                                     "scala", "swift",  "php"};
    if (fixed(a) != fixed(b) || (one_of(language, closed) && (hidden(a) || hidden(b)))) {
        return Fit::another;
    }
    const bool calls = analysis::extract::callable(a.kind());
    if (calls != analysis::extract::callable(b.kind())) {
        return indexer::overloads(language) ? Fit::another : Fit::perhaps;
    }
    if (!calls) { // a field of Java hides the other's
        return language == "java" || language == "cpp" ? Fit::another : Fit::same;
    }
    return indexer::overloads(language) ? parameters_alike(a, b) : Fit::same;
}

Fit declared_twice(const Def& a, const Def& b) {
    if (a.qualified() != b.qualified()) {
        return Fit::another;
    }
    const auto alike = b.language() == "c" ? Fit::same : parameters_alike(a, b);
    return weaker(alike, includes(a, b) || includes(b, a) ? Fit::same : Fit::perhaps);
}

bool implements_trait(const Def& a, const Def& b) {
    const auto of = [](const Def& in, const Def& trait) {
        const auto named = in.facts->receiver_of(in.def);
        const auto path = named.substr(0, named.find('<'));
        return in.language() == "rust" && !path.empty() && trait.owner &&
               path.substr(path.rfind(':') + 1) == trait.owner->name; // npos + 1 is 0
    };
    return of(a, b) || of(b, a);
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
    constexpr std::array<std::string_view, 6> opened{"ruby", "csharp", "c", "cpp", "swift", "objc"};
    return one_of(typed.language(), opened) && typed.qualified() == type.qualified() &&
                   analysis::extract::names_type(typed.kind())
               ? Fit::perhaps
               : Fit::another;
}

} // namespace ulsp::lsp::detail
