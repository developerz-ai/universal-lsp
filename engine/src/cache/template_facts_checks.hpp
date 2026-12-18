#ifndef ULSP_ENGINE_TEMPLATE_FACTS_CHECKS_HPP
#define ULSP_ENGINE_TEMPLATE_FACTS_CHECKS_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/cache/byte_codec.hpp"

namespace ulsp::cache::detail {

inline void check_template_facts(const ByteReader& in, const analysis::extract::FileFacts& f) {
    for (std::size_t row = 0; row < f.cpp->template_definition.size(); ++row) {
        if (row != 0 && f.cpp->template_definition[row] <= f.cpp->template_definition[row - 1]) {
            in.fail("class template definitions are not strictly ordered");
        }
        for (const char kind : f.str(f.cpp->template_kinds[row])) {
            if (std::string_view("tvmTVM?").find(kind) == std::string_view::npos) {
                in.fail("invalid class template parameter kind");
            }
        }
    }
    for (std::size_t row = 0; row < f.cpp->template_parameter_owner.size(); ++row) {
        const auto owner = f.cpp->template_parameter_owner[row];
        const auto parameter = f.cpp->template_parameter_index[row];
        if (owner >= f.cpp->template_kinds.size() ||
            parameter >= f.str(f.cpp->template_kinds[owner]).size() ||
            f.str(f.cpp->template_parameter_name[row]).empty() ||
            (row != 0 && (owner < f.cpp->template_parameter_owner[row - 1] ||
                          (owner == f.cpp->template_parameter_owner[row - 1] &&
                           parameter <= f.cpp->template_parameter_index[row - 1])))) {
            in.fail("invalid class template parameter name");
        }
    }
    for (std::size_t row = 0; row < f.cpp->template_default_owner.size(); ++row) {
        const auto owner = f.cpp->template_default_owner[row];
        const auto parameter = f.cpp->template_default_parameter[row];
        if (owner >= f.cpp->template_kinds.size() ||
            parameter >= f.str(f.cpp->template_kinds[owner]).size() ||
            (f.str(f.cpp->template_kinds[owner])[parameter] != 't' &&
             f.str(f.cpp->template_kinds[owner])[parameter] != 'm') ||
            f.str(f.cpp->template_default_type[row]).empty() ||
            (row != 0 && (owner < f.cpp->template_default_owner[row - 1] ||
                          (owner == f.cpp->template_default_owner[row - 1] &&
                           parameter <= f.cpp->template_default_parameter[row - 1])))) {
            in.fail("invalid class template default type");
        }
    }
}

} // namespace ulsp::cache::detail

#endif
