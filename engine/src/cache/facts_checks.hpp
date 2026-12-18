// What a decoded entry must hold before anyone reads its columns by each other's rows
// (facts_codec.cpp): every index and string reference has what it points at.
#ifndef ULSP_ENGINE_SRC_CACHE_FACTS_CHECKS_HPP
#define ULSP_ENGINE_SRC_CACHE_FACTS_CHECKS_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/cache/column_codec.hpp"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <vector>

namespace ulsp::cache::detail {

inline void check_definitions(const ByteReader& in, const std::vector<std::uint32_t>& column,
                              std::size_t defs, const char* what) {
    if (std::ranges::any_of(column, [defs](std::uint32_t def) {
            return def != analysis::extract::kNone && def >= defs;
        })) {
        in.fail(std::string(what) + " definition is out of range");
    }
}

/// An enclosing definition comes first, so a walk up the parents ends.
inline void check_parents(const ByteReader& in, const std::vector<std::uint32_t>& parent) {
    for (std::size_t row = 0; row < parent.size(); ++row) {
        if (parent[row] != analysis::extract::kNone && parent[row] >= row) {
            in.fail("a definition's parent does not precede it");
        }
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

inline void check_strings(const ByteReader& in, const analysis::extract::FileFacts& f) {
    using Names = std::vector<analysis::extract::StrRef>;
    for (const Names* column : std::initializer_list<const Names*>{&f.defs.name,
                                                                   &f.defs.qualified_name,
                                                                   &f.defs.type,
                                                                   &f.defs.static_parameters,
                                                                   &f.params.name,
                                                                   &f.refs.name,
                                                                   &f.refs.receiver,
                                                                   &f.refs.receiver_type,
                                                                   &f.imports.spec,
                                                                   &f.imports.bound_names,
                                                                   &f.namespace_directives.name,
                                                                   &f.namespace_aliases.name,
                                                                   &f.namespace_aliases.target,
                                                                   &f.cpp->usings.path,
                                                                   &f.cpp->hidden.name,
                                                                   &f.cpp->macro,
                                                                   &f.cpp->template_kinds,
                                                                   &f.cpp->template_parameter_name,
                                                                   &f.cpp->template_default_type,
                                                                   &f.cpp->member_alias_name,
                                                                   &f.cpp->member_alias_target,
                                                                   &f.cpp->argument_type,
                                                                   &f.cpp->parameter_type,
                                                                   &f.literals.label,
                                                                   &f.literals.value,
                                                                   &f.tests.name,
                                                                   &f.bindings.name,
                                                                   &f.bindings.type,
                                                                   &f.code_spans.text,
                                                                   &f.code_spans.section}) {
        if (std::ranges::any_of(*column, [&](analysis::extract::StrRef s) {
                return std::uint64_t{s.offset} + s.length > f.strings.size();
            })) {
            in.fail("a string reference points past the string pool");
        }
    }
}

} // namespace ulsp::cache::detail

#endif // ULSP_ENGINE_SRC_CACHE_FACTS_CHECKS_HPP
