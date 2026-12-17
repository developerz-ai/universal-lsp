// What a C++ receiver step carries (cpp_receivers.cpp, cpp_bases.cpp).
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_VALUE_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_VALUE_HPP

#include "lookup.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace ulsp::analysis::resolve {

/// A value's type, spelled where `file`, `at` and `enclosing` say. `cls`: the
/// class itself, when it is known already; `text` then holds only the `*`s.
struct Lookup::CppValue {
    std::string text;
    FileId file = 0;
    std::uint32_t at = extract::kNone;
    std::uint32_t enclosing = extract::kNone;
    std::optional<SymRef> cls;

    CppValue spelled(std::string_view type) const {
        return {std::string(type), file, at, enclosing, {}};
    }
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_VALUE_HPP
