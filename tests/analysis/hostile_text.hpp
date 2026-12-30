// Text no language would call its own, and what an extractor owes it: for the suites that run
// it over every compiled-in language.
#ifndef ULSP_TESTS_ANALYSIS_HOSTILE_TEXT_HPP
#define ULSP_TESTS_ANALYSIS_HOSTILE_TEXT_HPP

#include "analysis/parse/time_limit.hpp"
#include "engine/core/thread_time.hpp"
#include "facts_invariants.hpp"
#include "fixture_corpus.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <condition_variable>
#include <cstddef>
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

/// Requests stop when the budget runs out, unless destroyed first.
class Deadline {
public:
    explicit Deadline(std::chrono::milliseconds budget)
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

#if defined(__SANITIZE_THREAD__) // under which Luau's large file takes 10.1 s
inline constexpr auto kTimeOfACase = 3 * parse::kMaxFileTime;
#else
inline constexpr auto kTimeOfACase = parse::kMaxFileTime;
#endif

/// Extracts and checks what comes back. A case has to be as small as every grammar gets to the
/// end of: tree-sitter's error recovery is superlinear, and where it was cut short nothing is
/// known of the facts. The limit is the one the engine gives a file, and the extractor's own
/// passes, which nothing stops, have to keep it too: one that is quadratic in a file's depth or
/// width shows up here. Compiling the language's queries does not count (TimeLimit::Pause).
inline void expect_survives(const parse::Language& language, std::string_view text,
                            const extract::SkipPolicy& skip = kParseAnything) {
    const ulsp::core::ArenaScope scope;
    const parse::TimeLimit limit(kTimeOfACase);
    const auto facts = extract::extract_file_facts(language, text,
                                                   {.registry = &parse::LanguageRegistry::builtin(),
                                                    .stop = {},
                                                    .scratch = scope.resource(),
                                                    .skip = skip});
    ASSERT_TRUE(facts.has_value() && !limit.over())
        << "over the time a file may take: " << text.size() << " bytes starting '"
        << text.substr(0, 40) << "'";
    expect_well_formed(facts.value(), text);
}

/// Extracts `text`, which takes tree-sitter minutes, and is asked to stop `after` a while, by
/// another thread, as the engine asks: cancelled, and soon.
inline void expect_stops(const parse::Language& language, std::string_view text,
                         std::chrono::milliseconds after) {
    constexpr std::chrono::seconds kGrace{10};
    const auto extracted = [&](std::string_view what, std::stop_token stop) {
        const ulsp::core::ArenaScope scope;
        return extract::extract_file_facts(language, what,
                                           {.registry = &parse::LanguageRegistry::builtin(),
                                            .stop = std::move(stop),
                                            .scratch = scope.resource(),
                                            .skip = kParseAnything});
    };
    // The language's queries compile with its first file, and no request stops that: 3.5 s of
    // processor time for Swift under ASan.
    ASSERT_TRUE(extracted("x\n", {}).has_value());
    const Deadline deadline(after);
    const auto start = ulsp::core::thread_cpu_time(); // of this thread: a busy machine adds none
    const auto facts = extracted(text, deadline.token());
    const auto took = ulsp::core::thread_cpu_time() - start;
    ASSERT_FALSE(facts.has_value()) << "done before it was asked to stop: this tests nothing";
    EXPECT_EQ(facts.error().code(), ulsp::core::ErrorCode::cancelled);
    EXPECT_LT(took, after + kGrace) << "the stop request was not honoured";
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

/// One test per language: each has its own line in ctest's list, small enough for the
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
