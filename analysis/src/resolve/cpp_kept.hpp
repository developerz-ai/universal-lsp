// What the answers about one C or C++ file keep from one of its references to the next.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_KEPT_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_KEPT_HPP

#include "analysis/extract/file_facts.hpp"
#include "outcome.hpp"
#include "workspace.hpp"

#include <cstdint>
#include <optional>
#include <tuple>
#include <vector>

namespace ulsp::analysis::resolve {

struct CppKept {
    /// A name, the function around, what it is used as, what a call passes (kAnyArity: unknown).
    using Question = std::tuple<Sid, std::uint32_t, extract::RefContext, std::uint8_t, bool>;

    FlatMap<Question, Outcome> answers;
    /// Lookup::cpp_plain(), by function.
    FlatMap<std::uint32_t, bool> plain;
    /// Lookup::cpp_makes(), by macro, argument and cpp_macro_stretch().
    FlatMap<std::tuple<Sid, std::uint32_t, std::uint32_t>, std::optional<extract::MacroArgument>>
        made;
    std::optional<std::vector<std::uint32_t>> macro_lines;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_KEPT_HPP
