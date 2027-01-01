// What a decoded entry must hold before anyone reads its columns by each other's rows
// (facts_codec.cpp): every index and string reference has what it points at.
#ifndef ULSP_ENGINE_SRC_CACHE_FACTS_CHECKS_HPP
#define ULSP_ENGINE_SRC_CACHE_FACTS_CHECKS_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/cache/column_codec.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::cache::detail {

inline void check_rows(const ByteReader& in, std::size_t expected, std::size_t got,
                       const char* column) {
    if (expected != got) {
        in.fail(std::string("column ") + column + " has " + std::to_string(got) + " rows, " +
                std::to_string(expected) + " expected");
    }
}

template <class T>
void read_column(ByteReader& in, std::vector<T>& column, std::size_t rows, const char* name) {
    columns::get_column(in, column);
    check_rows(in, rows, column.size(), name);
}

/// One that a language without it leaves empty.
template <class T>
void read_optional(ByteReader& in, std::vector<T>& column, std::size_t rows, const char* name) {
    columns::get_column(in, column);
    check_rows(in, column.empty() ? 0 : rows, column.size(), name);
}

inline void check_definitions(const ByteReader& in, const std::vector<std::uint32_t>& column,
                              std::size_t defs, const char* what) {
    if (std::ranges::any_of(column, [defs](std::uint32_t def) {
            return def != analysis::extract::kNone && def >= defs;
        })) {
        in.fail(std::string(what) + " definition is out of range");
    }
}

/// What is around a row comes first, so a walk outwards ends.
inline void check_nested(const ByteReader& in, const std::vector<std::uint32_t>& around,
                         const char* what) {
    for (std::size_t row = 0; row < around.size(); ++row) {
        if (around[row] != analysis::extract::kNone && around[row] >= row) {
            in.fail(std::string(what) + "'s parent does not precede it");
        }
    }
}

/// A route row is about a route: what attaches it to its handler is a route's row.
inline void check_routes(const ByteReader& in, const analysis::extract::FileFacts& f) {
    if (std::ranges::any_of(f.routes->def, [&](std::uint32_t def) {
            return def >= f.defs.size() || f.defs.kind[def] != analysis::extract::DefKind::route;
        })) {
        in.fail("a route row is about no route definition");
    }
}

inline void check_bound_names(const ByteReader& in, const analysis::extract::Imports& imports) {
    for (std::size_t i = 0; i < imports.size(); ++i) {
        if (std::uint64_t{imports.first_bound[i]} + imports.bound_count[i] >
            imports.bound_names.size()) {
            in.fail("an import's bound names are out of range");
        }
    }
}

/// Every string reference column of `f`, which the decoder checks against its pool.
/// facts_codec_test counts them against file_facts.hpp and cpp_facts.hpp: a column
/// added there and not here fails it. The others are what `f` has on demand.
template <class Facts, class Directives, class Aliases, class Cpp, class Routes, class Spans,
          class Given>
auto string_columns(Facts& f, Directives& directives, Aliases& aliases, Cpp& cpp, Routes& routes,
                    Spans& spans, Given& given) {
    return std::array{&f.defs.name,
                      &f.defs.qualified_name,
                      &f.defs.type,
                      &f.defs.parameters,
                      &f.defs.receiver,
                      &f.defs.csharp_identity,
                      &f.params.name,
                      &f.refs.name,
                      &f.refs.receiver,
                      &f.refs.receiver_type,
                      &f.refs.csharp_identity,
                      &f.imports.spec,
                      &f.imports.restriction,
                      &f.imports.bound_names,
                      &f.imports.exported_names,
                      &directives.name,
                      &aliases.name,
                      &aliases.target,
                      &cpp.usings.path,
                      &cpp.hidden.name,
                      &cpp.hidden.type,
                      &cpp.macro,
                      &cpp.argument_type,
                      &cpp.handed.to,
                      &cpp.given.to,
                      &f.literals.label,
                      &f.literals.value,
                      &f.tests.name,
                      &routes.controller,
                      &routes.action,
                      &f.bindings.name,
                      &f.bindings.type,
                      &spans.text,
                      &spans.section,
                      &f.macro_names,
                      &given.macro,
                      &f.snippet_languages};
}

inline auto string_columns(const analysis::extract::FileFacts& f) {
    return string_columns(f, *f.namespace_directives, *f.namespace_aliases, *f.cpp, *f.routes,
                          *f.code_spans, *f.given);
}

/// The definitions that a type's name is written in (extract::kWrittenIn) are the file's.
inline void check_places(const ByteReader& in, const analysis::extract::FileFacts& f) {
    using analysis::extract::kWrittenIn;
    const auto beyond = [&](analysis::extract::StrRef ref) {
        const auto hint = f.str(ref);
        for (auto at = hint.find(kWrittenIn); at != std::string_view::npos;
             at = hint.find(kWrittenIn, at + 1)) {
            auto places = analysis::extract::written(hint.substr(at)).places;
            places = places.substr(0, places.find_first_not_of("0123456789/"));
            while (!places.empty()) {
                const auto row = analysis::extract::next_place(places);
                if (row != analysis::extract::kNone && row >= f.defs.size()) {
                    return true;
                }
            }
        }
        return false;
    };
    if (std::ranges::any_of(f.defs.type, beyond) ||
        std::ranges::any_of(f.refs.receiver_type, beyond)) {
        in.fail("a type is written in no definition");
    }
}

inline void check_strings(const ByteReader& in, const analysis::extract::FileFacts& f) {
    for (const auto* column : string_columns(f)) {
        if (std::ranges::any_of(*column, [&](analysis::extract::StrRef s) {
                return std::uint64_t{s.offset} + s.length > f.strings.size();
            })) {
            in.fail("a string reference points past the string pool");
        }
    }
}

/// Leaves of the pool what some column still names: a surface has few of its file's references
/// (reduce_to_surface), and would keep the names of them all. `total` is the end of `Till.total`.
inline void drop_unused_strings(analysis::extract::FileFacts& f) {
    for (std::size_t d = 0; d < f.defs.size(); ++d) {
        auto& name = f.defs.name[d];
        const auto whole = f.defs.qualified_name[d];
        if (f.str(whole).ends_with(f.str(name))) {
            name.offset = whole.offset + whole.length - name.length;
        }
    }
    using namespace analysis::extract;
    std::tuple<NamespaceDirectives, NamespaceAliases, CppFacts, Routes, CodeSpans, GivenItems> none;
    const auto held = [&]<class T>(analysis::OnDemand<T>& table) -> T& {
        return table.allocated() ? table.edit() : std::get<T>(none);
    };
    const auto columns =
        string_columns(f, held(f.namespace_directives), held(f.namespace_aliases), held(f.cpp),
                       held(f.routes), held(f.code_spans), held(f.given));
    std::vector<std::uint32_t> at(f.strings.size() + 1); // of a byte: how many name it
    for (const auto* column : columns) {
        for (const auto s : *column) {
            ++at[s.offset];
            --at[s.offset + s.length];
        }
    }
    std::string kept;
    std::uint32_t named = 0;
    for (std::size_t i = 0; i < at.size(); ++i) { // from here on: where it is in `kept`
        named += at[i];
        at[i] = static_cast<std::uint32_t>(kept.size());
        if (named != 0) {
            kept += f.strings[i];
        }
    }
    for (auto* column : columns) {
        for (auto& s : *column) {
            s.offset = at[s.offset];
        }
    }
    kept.shrink_to_fit();
    f.strings = std::move(kept);
}

} // namespace ulsp::cache::detail

#endif // ULSP_ENGINE_SRC_CACHE_FACTS_CHECKS_HPP
