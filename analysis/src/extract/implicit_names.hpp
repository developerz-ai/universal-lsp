// What an operator, a conversion and a destructor are called in C++ and C#, where the node of the
// name is not the name: `operator  ==`, and the `bool` of `operator bool(Till t)`.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_IMPLICIT_NAMES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_IMPLICIT_NAMES_HPP

#include "analysis/extract/operator_names.hpp"

#include <tree_sitter/api.h>

#include <optional>
#include <string>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Whether the node of its name is a type that the definition `def` uses: C#'s conversion.
inline bool named_by_a_type(TSNode def) {
    return std::string_view(ts_node_type(def)) == "conversion_operator_declaration";
}

/// Nothing for a definition with a name of its own. `text`: that of `name`, cut.
inline std::optional<std::string> implicit_name(std::string_view language, TSNode def, TSNode name,
                                                std::string_view text) {
    if (language == "cpp") {
        const std::string_view kind = ts_node_type(name);
        const bool implicit =
            kind == "operator_name" || kind == "operator_cast" || kind == "destructor_name";
        return implicit ? std::optional(operator_spelling(text)) : std::nullopt;
    }
    if (language == "csharp") {
        const std::string_view kind = ts_node_type(def);
        if (kind == "destructor_declaration") {
            return "~" + std::string(text);
        }
        if (named_by_a_type(def)) {
            return operator_spelling("operator " + std::string(text));
        }
    }
    return std::nullopt;
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_IMPLICIT_NAMES_HPP
