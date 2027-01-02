// Shared helpers for the analysis suites: extract a string as a language, read
// a fixture file.
#ifndef ULSP_TESTS_ANALYSIS_SUPPORT_HPP
#define ULSP_TESTS_ANALYSIS_SUPPORT_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/time_limit.hpp"
#include "engine/core/arena.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <fstream>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>

namespace ulsp::analysis::test {

inline const parse::Language& language(std::string_view id) {
    const auto* lang = parse::LanguageRegistry::builtin().find(id);
    if (lang == nullptr) {
        throw core::InvariantError("test::language", "no grammar " + std::string(id),
                                   "check the id");
    }
    return *lang;
}

/// Whatever the text looks like. The default policy turns most of what a suite makes up away as
/// minified, before the extractor sees it.
inline constexpr extract::SkipPolicy kParseAnything{
    .max_bytes = std::numeric_limits<std::size_t>::max(), .read_minified = true};

inline extract::FileFacts
extract(std::string_view id, std::string_view text,
        const parse::LanguageRegistry& registry = parse::LanguageRegistry::builtin(),
        const extract::SkipPolicy& skip = {}) {
    const core::ArenaScope scope;
    const auto* lang = registry.find(id);
    if (lang == nullptr) {
        throw core::InvariantError("test::language", "no grammar " + std::string(id),
                                   "check the id");
    }
    // Some suites write a text that is deep or long for what it does to the stack, and under a
    // sanitizer that takes longer than a file may: how long is hostile_text.hpp's question.
    std::optional<parse::TimeLimit> limit;
    if (!parse::TimeLimit::held()) {
        limit.emplace(std::chrono::minutes{5});
    }
    auto facts = extract::extract_file_facts(
        *lang, text,
        {.registry = &registry, .stop = {}, .scratch = scope.resource(), .skip = skip});
    return std::move(facts).value();
}

inline std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw core::IoError("test::read_file", "cannot read " + path, "check the fixture path");
    }
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

/// Index of the first definition whose qualified name is `qualified`, or kNone.
inline std::uint32_t find_def(const extract::FileFacts& f, std::string_view qualified) {
    for (std::uint32_t i = 0; i < f.defs.size(); ++i) {
        if (f.str(f.defs.qualified_name[i]) == qualified) {
            return i;
        }
    }
    return extract::kNone;
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_SUPPORT_HPP
