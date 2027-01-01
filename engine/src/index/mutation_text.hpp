// What the checks of a mutation read in plain text (mutation_uses.cpp, mutation_evidence.cpp).
#ifndef ULSP_ENGINE_SRC_INDEX_MUTATION_TEXT_HPP
#define ULSP_ENGINE_SRC_INDEX_MUTATION_TEXT_HPP

#include "engine/core/path_encoding.hpp"

#include <algorithm>
#include <string>
#include <string_view>

namespace ulsp::indexer {

inline std::string_view trim(std::string_view s) {
    const auto start = s.find_first_not_of(" \t\r\n");
    return start == std::string_view::npos
               ? std::string_view{}
               : s.substr(start, s.find_last_not_of(" \t\r\n") - start + 1);
}

/// What is in the quotes; "" for a text that is no string in quotes of one kind.
inline std::string_view unquote(std::string_view text) {
    if (text.size() >= 2 && (text.front() == '"' || text.front() == '\'') &&
        text.back() == text.front()) {
        return text.substr(1, text.size() - 2);
    }
    return {};
}

/// `shop.till` of `shop/till.py`, and `shop` of its `__init__.py`.
inline std::string module_name(std::string_view path) {
    auto module = core::path_to_utf8(core::path_from_utf8(path).replace_extension());
    std::ranges::replace(module, '/', '.');
    if (module.ends_with(".__init__")) {
        module.resize(module.size() - 9);
    }
    return module;
}

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_MUTATION_TEXT_HPP
