#include "analysis/extract/rust_macro_names.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace ulsp::analysis::extract {

bool rust_known_macro(std::string_view name) noexcept {
    // std and core; log and tracing; anyhow; tokio and futures; serde_json. Sorted.
    static constexpr auto names = std::to_array<std::string_view>({"anyhow",
                                                                   "assert",
                                                                   "assert_eq",
                                                                   "assert_matches",
                                                                   "assert_ne",
                                                                   "bail",
                                                                   "compile_error",
                                                                   "concat",
                                                                   "dbg",
                                                                   "debug",
                                                                   "debug_assert",
                                                                   "debug_assert_eq",
                                                                   "debug_assert_ne",
                                                                   "debug_span",
                                                                   "ensure",
                                                                   "env",
                                                                   "eprint",
                                                                   "eprintln",
                                                                   "error",
                                                                   "error_span",
                                                                   "event",
                                                                   "format",
                                                                   "format_args",
                                                                   "info",
                                                                   "info_span",
                                                                   "join",
                                                                   "json",
                                                                   "matches",
                                                                   "option_env",
                                                                   "panic",
                                                                   "pin",
                                                                   "print",
                                                                   "println",
                                                                   "select",
                                                                   "span",
                                                                   "todo",
                                                                   "trace",
                                                                   "trace_span",
                                                                   "try_join",
                                                                   "unimplemented",
                                                                   "unreachable",
                                                                   "vec",
                                                                   "warn",
                                                                   "warn_span",
                                                                   "write",
                                                                   "writeln"});
    static_assert(std::ranges::is_sorted(names));
    return std::ranges::binary_search(names, name);
}

bool rust_std_macro(std::string_view name) noexcept {
    static constexpr auto others = std::to_array<std::string_view>(
        {"anyhow",    "assert_matches", "bail",       "debug",    "debug_span",
         "ensure",    "error",          "error_span", "event",    "info",
         "info_span", "join",           "json",       "pin",      "select",
         "span",      "trace",          "trace_span", "try_join", "warn",
         "warn_span"});
    static_assert(std::ranges::is_sorted(others));
    return rust_known_macro(name) && !std::ranges::binary_search(others, name);
}

bool rust_expression_macro(std::string_view name) noexcept {
    return name != "select" && rust_known_macro(name);
}

bool rust_macro_crate(std::string_view name) noexcept {
    static constexpr auto names = std::to_array<std::string_view>(
        {"alloc", "anyhow", "core", "futures", "log", "serde_json", "std", "tokio", "tracing"});
    return std::ranges::find(names, name) != names.end();
}

bool rust_hands_on_macro(std::string_view crate, std::string_view name) noexcept {
    static constexpr auto known = std::to_array<std::pair<std::string_view, std::string_view>>(
        {{"lazy_static", "lazy_static"},
         {"pin_project", "pin_project_lite"},
         {"thread_local", "std"}});
    return std::ranges::any_of(known, [&](const auto& each) {
        return name == each.first && (crate.empty() || crate == each.second);
    });
}

} // namespace ulsp::analysis::extract
