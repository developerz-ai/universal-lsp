#include "analysis/resolve/included_text.hpp"

#include "paths.hpp"

#include <algorithm>
#include <cstdint>

namespace ulsp::analysis::resolve {

bool includes_text(std::string_view language) noexcept {
    return language == "c" || language == "cpp";
}

bool is_header(std::string_view path) noexcept {
    return paths::c_header(path);
}

std::vector<IncludedText> included_texts(std::string_view path, const extract::FileFacts& facts) {
    std::vector<IncludedText> out;
    if (!includes_text(facts.language)) {
        return out;
    }
    for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
        if (std::ranges::binary_search(facts.cpp->angled, i)) {
            continue;
        }
        const auto spec = facts.str(facts.imports.spec[i]);
        auto ending = spec;
        while (ending.starts_with("./") || ending.starts_with("../")) {
            ending.remove_prefix(ending.find('/') + 1);
        }
        if (!ending.empty()) {
            out.push_back({.beside = paths::join(paths::dirname(path), spec).value_or(""),
                           .ending = std::string(ending)});
        }
    }
    return out;
}

} // namespace ulsp::analysis::resolve
