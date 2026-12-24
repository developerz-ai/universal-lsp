// Text no language would call its own, and what an extractor owes it: for the suites that run
// it over every compiled-in language.
#ifndef ULSP_TESTS_ANALYSIS_HOSTILE_TEXT_HPP
#define ULSP_TESTS_ANALYSIS_HOSTILE_TEXT_HPP

#include "engine/core/thread_time.hpp"
#include "facts_invariants.hpp"
#include "fixture_corpus.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace ulsp::analysis::test {

// Parse whatever the text looks like: the default policy would turn most of
// these inputs away as minified before the extractor saw them.
inline constexpr extract::SkipPolicy kParseAnything{
    .max_bytes = std::numeric_limits<std::size_t>::max(),
    .minified_line_bytes = std::numeric_limits<std::size_t>::max(),
    .minified_average_line = std::numeric_limits<std::size_t>::max()};

// tree-sitter's error recovery is superlinear on some inputs (20 000 unclosed
// `def f():` in C++, JavaScript, Go, Rust, Lua: more than a minute in a debug
// build). Nothing here can make it finish; what the engine promises is that
// the parse stops when asked to. So a case gets this long — the sizes below
// are chosen to fit, but a sanitizer or a busy machine may not let them — and
// then has to come back cancelled within the grace.
inline constexpr std::chrono::seconds kBudget{2};
inline constexpr std::chrono::seconds kGrace{10};

/// Requests stop when the budget runs out, unless destroyed first.
class Deadline {
public:
    explicit Deadline(std::chrono::seconds budget)
        : timer_([this, budget](const std::stop_token& done) {
              std::unique_lock lock(mutex_);
              (void)wake_.wait_for(lock, done, budget, [] { return false; });
              if (!done.stop_requested()) {
                  stop_.request_stop();
              }
          }) {}

    std::stop_token token() const { return stop_.get_token(); }

private:
    std::stop_source stop_;
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::jthread timer_;
};

/// What the first file of a language does before it is parsed, and no request stops: 3.5 s
/// of processor time for Swift under ASan, 15 s of wall time beside six other builds.
inline void compile_queries(const parse::Language& language) {
    const ulsp::core::ArenaScope scope;
    ASSERT_TRUE(extract::extract_file_facts(language, "x\n",
                                            {.registry = &parse::LanguageRegistry::builtin(),
                                             .stop = {},
                                             .scratch = scope.resource(),
                                             .skip = kParseAnything})
                    .has_value());
}

/// Extracts under the budget and checks what comes back: FileFacts, or
/// Cancelled when the budget ran out — and then soon after it did.
inline void expect_survives(const parse::Language& language, std::string_view text,
                            const extract::SkipPolicy& skip = kParseAnything,
                            std::chrono::seconds budget = kBudget) {
    compile_queries(language);
    const Deadline deadline(budget);
    const ulsp::core::ArenaScope scope;
    const auto start = ulsp::core::thread_cpu_time(); // of this thread: a busy machine adds none
    const auto facts = extract::extract_file_facts(language, text,
                                                   {.registry = &parse::LanguageRegistry::builtin(),
                                                    .stop = deadline.token(),
                                                    .scratch = scope.resource(),
                                                    .skip = skip});
    const auto took = ulsp::core::thread_cpu_time() - start;
    // What can be stopped is tree-sitter's parse and its query cursor. The
    // extractor's own passes after them cannot, so they have to be quick: one
    // that is quadratic in a file's depth or width shows up here.
    ASSERT_LT(took, budget + kGrace) << "the stop request was not honoured: " << text.size()
                                     << " bytes starting '" << text.substr(0, 40) << "'";
    if (!facts.has_value()) {
        ASSERT_EQ(facts.error().code(), ulsp::core::ErrorCode::cancelled);
        // Not a failure, but what a file that stalls an index worker looks like.
        std::fprintf(stderr, "stopped after %lld s: %zu bytes starting '%.24s'\n",
                     static_cast<long long>(budget.count()), text.size(),
                     std::string(text.substr(0, 24)).c_str());
        return;
    }
    expect_well_formed(facts.value(), text);
}

inline std::string repeated(std::string_view unit, std::size_t times) {
    std::string out;
    out.reserve(unit.size() * times);
    for (std::size_t i = 0; i < times; ++i) {
        out += unit;
    }
    return out;
}

inline const std::map<std::string, std::string, std::less<>>& samples() {
    static const auto map = [] {
        std::map<std::string, std::string, std::less<>> out;
        for (auto& sample : fixture_corpus(ULSP_ANALYSIS_FIXTURES)) {
            out.emplace(std::move(sample.language), std::move(sample.source));
        }
        return out;
    }();
    return map;
}

// A language without a fixture still gets text that is mostly words, brackets
// and strings: enough for its grammar to recover into something.
inline constexpr std::string_view kPolyglot =
    "import a.b\nclass Box { fn get(self) { return self.v } }\n"
    "def use(b):\n  x = Box(1)\n  return b.get() + \"s\"\n"
    "# Title\n<div class=\"c\">{{ value }}</div>\n";

inline std::string_view sample_for(const parse::Language& language) {
    const auto it = samples().find(language.id());
    return it == samples().end() ? kPolyglot : std::string_view(it->second);
}

/// One test per language: each is its own ctest process, small enough for the
/// per-test budget, and a grammar that misbehaves is named by the test's name.
class EachLanguage : public ::testing::TestWithParam<std::string> {
protected:
    static const parse::Language& language() { return test::language(GetParam()); }

    static std::string_view sample() { return sample_for(language()); }
};

// The name scripts/lib/suites.ts knows a list of language ids by.
inline std::vector<std::string> builtin_ids() {
    std::vector<std::string> ids;
    for (const auto& language : parse::LanguageRegistry::builtin().languages()) {
        ids.emplace_back(language->id());
    }
    return ids;
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_HOSTILE_TEXT_HPP
