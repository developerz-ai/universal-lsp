// Property: for every compiled-in language(), extraction of hostile input —
// malformed, deeply nested, not UTF-8, CRLF, astral-plane, truncated, mutated —
// never crashes and comes back within a budget: with well-formed FileFacts
// (every range inside the text, every string inside the table, valid UTF-8
// from valid UTF-8, every row index backwards or absent), or cancelled where
// tree-sitter itself needed longer. The sanitizer lane runs this suite too;
// fuzz_extract is the open-ended version of it (nightly).
#include "analysis/parse/parser_pool.hpp"
#include "facts_invariants.hpp"
#include "fixture_corpus.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#if defined(__unix__) || defined(__APPLE__)
#include <pthread.h>
#endif

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <map>
#include <mutex>
#include <random>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;

// Parse whatever the text looks like: the default policy would turn most of
// these inputs away as minified before the extractor saw them.
constexpr extract::SkipPolicy kParseAnything{
    .max_bytes = std::numeric_limits<std::size_t>::max(),
    .minified_line_bytes = std::numeric_limits<std::size_t>::max(),
    .minified_average_line = std::numeric_limits<std::size_t>::max()};

// tree-sitter's error recovery is superlinear on some inputs (20 000 unclosed
// `def f():` in C++, JavaScript, Go, Rust, Lua: more than a minute in a debug
// build). Nothing here can make it finish; what the engine promises is that
// the parse stops when asked to. So a case gets this long — the sizes below
// are chosen to fit, but a sanitizer or a busy machine may not let them — and
// then has to come back cancelled within the grace.
constexpr std::chrono::seconds kBudget{2};
constexpr std::chrono::seconds kGrace{10};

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

/// Extracts under the budget and checks what comes back: FileFacts, or
/// Cancelled when the budget ran out — and then soon after it did.
void expect_survives(const parse::Language& language, std::string_view text,
                     const extract::SkipPolicy& skip = kParseAnything,
                     std::chrono::seconds budget = kBudget) {
    const Deadline deadline(budget);
    const ulsp::core::ArenaScope scope;
    const auto start = std::chrono::steady_clock::now();
    const auto facts = extract::extract_file_facts(language, text,
                                                   {.registry = &parse::LanguageRegistry::builtin(),
                                                    .stop = deadline.token(),
                                                    .scratch = scope.resource(),
                                                    .skip = skip});
    const auto took = std::chrono::steady_clock::now() - start;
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
    test::expect_well_formed(facts.value(), text);
}

std::string repeated(std::string_view unit, std::size_t times) {
    std::string out;
    out.reserve(unit.size() * times);
    for (std::size_t i = 0; i < times; ++i) {
        out += unit;
    }
    return out;
}

const std::map<std::string, std::string, std::less<>>& samples() {
    static const auto map = [] {
        std::map<std::string, std::string, std::less<>> out;
        for (auto& sample : test::fixture_corpus(ULSP_ANALYSIS_FIXTURES)) {
            out.emplace(std::move(sample.language), std::move(sample.source));
        }
        return out;
    }();
    return map;
}

// A language without a fixture still gets text that is mostly words, brackets
// and strings: enough for its grammar to recover into something.
constexpr std::string_view kPolyglot = "import a.b\nclass Box { fn get(self) { return self.v } }\n"
                                       "def use(b):\n  x = Box(1)\n  return b.get() + \"s\"\n"
                                       "# Title\n<div class=\"c\">{{ value }}</div>\n";

std::string_view sample_for(const parse::Language& language) {
    const auto it = samples().find(language.id());
    return it == samples().end() ? kPolyglot : std::string_view(it->second);
}

/// One test per language: each is its own ctest process, small enough for the
/// per-test budget, and a grammar that misbehaves is named by the test's name.
class Robustness : public ::testing::TestWithParam<std::string> {
protected:
    static const parse::Language& language() { return test::language(GetParam()); }

    static std::string_view sample() { return sample_for(language()); }
};

// The name scripts/lib/suites.ts knows a list of language ids by.
std::vector<std::string> builtin_ids() {
    std::vector<std::string> ids;
    for (const auto& language : parse::LanguageRegistry::builtin().languages()) {
        ids.emplace_back(language->id());
    }
    return ids;
}

INSTANTIATE_TEST_SUITE_P(Languages, Robustness, ::testing::ValuesIn(builtin_ids()),
                         [](const auto& param_info) { return param_info.param; });

TEST(RobustnessCorpus, EveryFixtureLanguageIsCompiledIn) {
    // The corpus must not shrink to nothing because a directory was renamed.
    EXPECT_GE(samples().size(), 16U);
}

TEST_P(Robustness, EmptyAndNearEmptyText) {
    {
        for (const std::string_view text : {"",
                                            "\n",
                                            "\r",
                                            "\r\n",
                                            " ",
                                            "\t",
                                            "\xEF\xBB\xBF",
                                            "\xEF\xBB\xBF\n",
                                            "x",
                                            "\"",
                                            "'",
                                            "(",
                                            ")",
                                            "{",
                                            "}",
                                            "<",
                                            "\\",
                                            "/*",
                                            "#",
                                            "@",
                                            "`"}) {
            SCOPED_TRACE("text '" + std::string(text) + "'");
            expect_survives(language(), text);
        }
    }
}

TEST_P(Robustness, BytesThatAreNotUtf8) {
    {
        // Lone continuation, truncated 4-byte lead, overlong NUL, a UTF-16
        // surrogate encoded as UTF-8, bytes no encoding has, Latin-1 text.
        for (const std::string_view bad :
             {"\x80", "\xF0\x9F", "\xC0\x80", "\xED\xA0\x80", "\xFF\xFE\xFD", "caf\xE9"}) {
            SCOPED_TRACE("bytes of length " + std::to_string(bad.size()));
            expect_survives(language(), bad);
            // Inside a file that is otherwise the language: after a third of
            // it, and at its very end.
            std::string text(sample());
            text.insert(text.size() / 3, bad);
            expect_survives(language(), text);
            expect_survives(language(), std::string(sample()) + std::string(bad));
        }
        // A UTF-16 file read as bytes: NUL in the first block means binary,
        // and the default policy does not parse it.
        std::string utf16;
        for (const char c : sample().substr(0, 400)) {
            utf16 += c;
            utf16 += '\0';
        }
        const ulsp::core::ArenaScope scope;
        const auto facts = extract::extract_file_facts(
            language(), utf16,
            {.registry = nullptr, .stop = {}, .scratch = scope.resource(), .skip = {}});
        ASSERT_TRUE(facts.has_value());
        EXPECT_TRUE(facts.value().unparsed);
        EXPECT_EQ(facts.value().skip, extract::SkipReason::binary);
    }
}

TEST_P(Robustness, AstralPlaneCharactersAnywhere) {
    {
        // U+1F600 and U+1D4B3 (a letter: legal in an identifier where the
        // language allows Unicode ones), four bytes each.
        expect_survives(language(), "x\xF0\x9D\x92\xB3 = \"\xF0\x9F\x98\x80\"\n");
        for (std::uint32_t seed = 1; seed <= 8; ++seed) {
            SCOPED_TRACE("seed " + std::to_string(seed));
            std::mt19937 rng(seed);
            std::string text(sample());
            for (int i = 0; i < 24; ++i) {
                auto at = std::uniform_int_distribution<std::size_t>(0, text.size())(rng);
                // Between two characters, never inside one.
                while (at < text.size() &&
                       (static_cast<unsigned char>(text[at]) & 0xC0U) == 0x80U) {
                    ++at;
                }
                text.insert(at, (rng() & 1U) != 0 ? "\xF0\x9F\x98\x80" : "\xF0\x9D\x92\xB3");
            }
            // The text is still valid UTF-8, so every name cut out of it must
            // be valid too.
            ASSERT_TRUE(test::valid_utf8(text));
            expect_survives(language(), text);
        }
    }
}

TEST_P(Robustness, CrlfLineEndings) {
    {
        std::string crlf;
        for (const char c : sample()) {
            if (c == '\n') {
                crlf += '\r';
            }
            crlf += c;
        }
        expect_survives(language(), crlf);
        // Old Mac line endings, and a file that mixes all three.
        std::string cr(sample());
        std::ranges::replace(cr, '\n', '\r');
        expect_survives(language(), cr);
        expect_survives(language(), crlf + std::string(sample()) + cr);
    }
}

TEST_P(Robustness, DeepBrackets) {
    constexpr std::size_t kDepth = 1'000;
    for (const std::string_view open : {"(", "[", "{", "<", "-", "!"}) {
        SCOPED_TRACE("nesting '" + std::string(open) + "'");
        expect_survives(language(), repeated(open, kDepth));
    }
    // Balanced: the tree really is that deep, not one long error.
    expect_survives(language(), repeated("(", kDepth) + "x" + repeated(")", kDepth));
    expect_survives(language(), repeated("{", kDepth) + repeated("}", kDepth));
    expect_survives(language(), repeated("[", kDepth) + "1" + repeated("]", kDepth));
}

// Statements that never close: where tree-sitter's error recovery is slowest,
// so few of each.
TEST_P(Robustness, UnclosedStatements) {
    for (const std::string_view open :
         {"f(", "if x {\n", "def f():\n ", "function f() {", "<div>", "> "}) {
        SCOPED_TRACE("nesting '" + std::string(open) + "'");
        expect_survives(language(), repeated(open, 400));
    }
    // A member chain: every use has all of the chain before it as its
    // receiver. Long enough for facts that grow with its square to show.
    expect_survives(language(), repeated("a.", 1'000));
}

// Definitions in definitions: each one's qualified name holds every name
// above it. Deep enough for names that grow with the square to show.
void expect_nested_survives(const parse::Language& language, std::string_view open,
                            std::string_view close) {
    SCOPED_TRACE("nested '" + std::string(open) + "'");
    expect_survives(language, repeated(open, 3'000) + repeated(close, 3'000));
}

TEST_P(Robustness, NestedFunctionsAndClasses) {
    expect_nested_survives(language(), "function f() {", "}");
    expect_nested_survives(language(), "class A {", "}");
}

TEST_P(Robustness, NestedNamespacesAndModules) {
    expect_nested_survives(language(), "namespace a {", "}");
    expect_nested_survives(language(), "module A\n", "end\n");
}

// The file that found it: C++ recovers from 20 000 unclosed `function f() {`
// with one ERROR node of 40 000 children, and asking tree-sitter for the
// parent of each definition under it was 20 000 walks along them: minutes.
// Parsed first, so the budget is the extractor's alone, and it has to finish:
// a parse cut short by the deadline would never reach the parents. Linear
// extraction takes about 1 s in a dev build and 7 s under ASan, so 30 s still
// tells linear from quadratic without flaking under the sanitizers.
TEST(RobustnessCorpus, AWideErrorNodeDoesNotCostAWalkPerDefinition) {
    const auto text = repeated("function f() {", 20'000);
    const auto& language = test::language("cpp");
    const auto tree = parse::parse({.language = language.ts_language(),
                                    .bytes = text,
                                    .old_tree = nullptr,
                                    .included_ranges = {}},
                                   {})
                          .value();
    const Deadline deadline(std::chrono::seconds{30});
    const ulsp::core::ArenaScope scope;
    const auto facts = extract::extract_from_tree(language, tree.get(), text,
                                                  {.registry = nullptr,
                                                   .stop = deadline.token(),
                                                   .scratch = scope.resource(),
                                                   .skip = kParseAnything});
    ASSERT_TRUE(facts.has_value()) << "extraction from the tree did not finish in 30 s";
    EXPECT_GT(facts.value().defs.size(), 1'000U) << "no definitions: no parent was asked for";
    test::expect_well_formed(facts.value(), text);
}

/// Runs `body` on a thread with a stack of `bytes` (POSIX; elsewhere on this
/// thread, where Windows' own 1 MiB is the small stack already).
template <class Body>
void on_a_stack_of(std::size_t bytes, Body body) {
#if defined(__unix__) || defined(__APPLE__)
    pthread_attr_t attributes;
    ASSERT_EQ(pthread_attr_init(&attributes), 0);
    ASSERT_EQ(pthread_attr_setstacksize(&attributes, bytes), 0);
    pthread_t thread{};
    const auto run = [](void* arg) -> void* {
        (*static_cast<Body*>(arg))();
        return nullptr;
    };
    ASSERT_EQ(pthread_create(&thread, &attributes, run, &body), 0);
    ASSERT_EQ(pthread_join(thread, nullptr), 0);
    ASSERT_EQ(pthread_attr_destroy(&attributes), 0);
#else
    (void)bytes;
    body();
#endif
}

// Found on Windows, where a thread has 1 MiB of stack: `""""...` in Lua is
// 5 000 chained calls, and Tier 3 followed them 200 levels down, each level
// frames of several kilobytes in a debug build. The walk is bounded in bytes
// now (types::detail::kMaxWalkStack, 256 KiB), whatever a frame costs. Here
// the same shapes run on a stack that bound fits and little else does: where
// frames are large (a sanitizer's, Windows' own 1 MiB without one) the old
// depth overflows it, and anywhere, so does a new walk that recurses on what
// the input nests.
TEST(RobustnessCorpus, DeepExpressionsFitASmallStack) {
#if defined(ULSP_CORE_ASAN)
    constexpr std::size_t kStack = 448U * 1024U; // redzones around every frame
#else
    constexpr std::size_t kStack = 320U * 1024U;
#endif
    on_a_stack_of(kStack, [] {
        for (const std::string_view id : {"lua", "typescript", "python", "java"}) {
            SCOPED_TRACE("language " + std::string(id));
            const auto& language = test::language(id);
            expect_survives(language, repeated("\"", 2'001)); // Lua: 1 000 chained calls
            expect_survives(language, repeated("f(", 1'000) + "x" + repeated(")", 1'000));
            expect_survives(language, "x = a" + repeated(".b()", 1'000) + "\n");
            expect_survives(language, "x = " + repeated("[", 1'000) + repeated("]", 1'000) + "\n");
        }
    });
}

// tree-sitter does not finish this one in a minute (debug build). With or
// without facts, it is back when the budget ends.
TEST(RobustnessCorpus, AParseThatCannotFinishStopsWhenAsked) {
    for (const std::string_view id : {"cpp", "lua", "go"}) {
        SCOPED_TRACE("language " + std::string(id));
        expect_survives(test::language(id), repeated("def f():\n ", 20'000), kParseAnything,
                        std::chrono::seconds{1});
    }
}

TEST_P(Robustness, LongLinesAndUnterminatedTokens) {
    {
        expect_survives(language(), std::string(50'000, 'a'));
        expect_survives(language(), repeated("a ", 10'000));
        expect_survives(language(), repeated("\"", 10'001));
        expect_survives(language(), repeated("'", 10'001));
        expect_survives(language(), "/*" + std::string(sample()));
        expect_survives(language(), "\"" + std::string(sample()));
        expect_survives(language(), "`" + std::string(sample()));
        expect_survives(language(), repeated("\n", 50'000));
    }
}

TEST_P(Robustness, LargeFile) {
    {
        // Past the default limit the file is not parsed at all ...
        const auto big = repeated(sample(), ((std::size_t{1} << 20) / sample().size()) + 1);
        const ulsp::core::ArenaScope scope;
        const auto skipped = extract::extract_file_facts(
            language(), big,
            {.registry = nullptr, .stop = {}, .scratch = scope.resource(), .skip = {}});
        ASSERT_TRUE(skipped.has_value());
        EXPECT_EQ(skipped.value().skip, extract::SkipReason::too_large);
    }
    // ... and under it, a file of some size extracts like any other.
    {
        expect_survives(language(),
                        repeated(sample(), ((std::size_t{1} << 16) / sample().size()) + 1));
    }
}

TEST_P(Robustness, TruncatedAnywhere) {
    {
        constexpr std::size_t kCuts = 48;
        for (std::size_t cut = 1; cut <= kCuts; ++cut) {
            SCOPED_TRACE("cut " + std::to_string(cut) + "/" + std::to_string(kCuts));
            expect_survives(language(), sample().substr(0, sample().size() * cut / kCuts));
            expect_survives(language(), sample().substr(sample().size() * cut / (kCuts + 1)));
        }
    }
}

TEST_P(Robustness, RandomByteMutations) {
    using namespace std::string_view_literals; // the NUL is one of the bytes
    constexpr auto kBytes = "(){}[]<>\"'`\\/*#;:,.=\n\r\t \0\xFF\x80\xF0"sv;
    {
        for (std::uint32_t seed = 1; seed <= 40; ++seed) {
            SCOPED_TRACE("seed " + std::to_string(seed));
            std::mt19937 rng(seed);
            std::string text(sample());
            for (int i = 0; i < 12 && !text.empty(); ++i) {
                const auto at = std::uniform_int_distribution<std::size_t>(0, text.size() - 1)(rng);
                const char byte = kBytes[rng() % kBytes.size()];
                switch (rng() % 3) {
                case 0:
                    text[at] = byte;
                    break;
                case 1:
                    text.insert(at, 1, byte);
                    break;
                default:
                    text.erase(at, 1 + (rng() % 16));
                    break;
                }
            }
            expect_survives(language(), text);
            expect_survives(language(), text, {}); // and as the index sees it
        }
    }
}

TEST_P(Robustness, AStopRequestedBeforehandIsCancelledNotExtracted) {
    {
        {
            std::stop_source stop;
            stop.request_stop();
            const ulsp::core::ArenaScope scope;
            const auto facts = extract::extract_file_facts(language(), sample(),
                                                           {.registry = nullptr,
                                                            .stop = stop.get_token(),
                                                            .scratch = scope.resource(),
                                                            .skip = {}});
            ASSERT_FALSE(facts.has_value());
            EXPECT_EQ(facts.error().code(), ulsp::core::ErrorCode::cancelled);
        }
        // The thread's parser and cursor are fit for the next file.
        expect_survives(language(), sample());
    }
}

} // namespace
