// What is asked of each name in a text costs the text, not the text a name, in steps (steps.hpp):
// a string of one long path, brackets nobody shuts, one name in every function of a file.
#include "analysis/extract/code_words.hpp"
#include "analysis/parse/go_new.hpp"
#include "steps.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <functional>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

std::string repeated(int n, std::string_view one) {
    std::string out;
    for (int i = 0; i < n; ++i) {
        for (const char c : one) {
            out += c == '%' ? std::to_string(i) : std::string(1, c);
        }
    }
    return out;
}

TEST(TextSteps, AGoNewLooksForItsBracketOnce) {
    for (const std::string one : {"new(a[", "new(a[new(5)", "new(a[b])\n", "func(", "interface{"}) {
        const auto cost = [&](int n) {
            const auto text = repeated(n, one);
            return ulsp::test::steps_of([&] { (void)parse::go_new_of_values(text); });
        };
        EXPECT_LE(ulsp::test::growth(cost, 500), ulsp::test::linear) << one;
    }
}

#ifdef __linux__
// Whoever reads that a count grew has to know where: here `n` times over a text that is `n` long.
TEST(TextSteps, AGrowthThatIsTooMuchNamesItsFunctions) {
    const auto cost = [](int n) {
        const auto text = repeated(n, "new(a[b])\n");
        return ulsp::test::steps_of([&] {
            for (int i = 0; i < n; ++i) {
                (void)parse::go_new_of_values(text);
            }
        });
    };
    (void)cost(10); // Warm the input before comparing ordinary measurements.
    const auto before = cost(10);
    testing::internal::CaptureStderr();
    EXPECT_GT(ulsp::test::growth(cost, 10), ulsp::test::linear);
    const auto said = testing::internal::GetCapturedStderr();
    EXPECT_NE(said.find("steps at 80, "), std::string::npos) << said;
    EXPECT_NE(said.find(" before: ulsp::analysis::parse::"), std::string::npos) << said;
    EXPECT_GT(before, 0U);
    EXPECT_EQ(cost(10), before);
}
#endif

/// `"fooBar.fooBar. ..."`: each is asked, as a question about `fooBar` does.
TEST(TextSteps, AStringOfOneLongPathIsWalkedForItsLastName) {
    using Asks = std::function<bool(std::string_view, std::size_t)>;
    constexpr std::size_t length = 6;
    const Asks names = [](std::string_view text, std::size_t at) {
        return extract::names_it(text, at, length);
    };
    const Asks runs = [](std::string_view text, std::size_t at) {
        const extract::Span all{0, static_cast<std::uint32_t>(text.size())};
        return extract::in_a_program(text, all, at, length);
    };
    for (const auto& [asks, end] : {std::pair{names, "\""}, std::pair{runs, "(1)\""}}) {
        const auto cost = [&](int n) {
            const auto text = "\"" + repeated(n, "fooBar.") + "fooBar" + end;
            return ulsp::test::steps_of([&] {
                for (std::size_t at = 1; at < text.size(); at += length + 1) {
                    const bool last = text.find('.', at) == std::string::npos;
                    if (text.compare(at, length, "fooBar") == 0) {
                        EXPECT_EQ(asks(text, at), last) << at;
                    }
                }
            });
        };
        EXPECT_LE(ulsp::test::growth(cost, 500), ulsp::test::linear);
    }
}

TEST(TextSteps, OneNameInEveryFunctionIsLookedForInItsOwn) {
    const auto cost = [](int n) {
        const auto text = "package a\n" + repeated(n, "func f%(s T) { s.Go() }\n");
        return ulsp::test::steps_of([&] {
            const auto facts = test::extract("go", text);
            EXPECT_EQ(facts.str(facts.refs.receiver[facts.refs.size() - 1]), "s");
        });
    };
    EXPECT_LE(ulsp::test::growth(cost, 500), ulsp::test::linear);
}

/// Each string of Python that may be a type is looked for in the tree, and each that is one parsed.
TEST(TextSteps, ATypeInQuotesIsReadOnce) {
    struct Row {
        std::string before;
        std::string each;
        std::string after;
    };

    for (const auto& [before, each, after] :
         {Row{"", "def f%(x: \"A | B%\") -> \"list[A]\": ...\n", ""},
          Row{"x: Callable[[", "\"A%\", ", "int], None]\n"}, Row{"x: Literal[", "\"a%\", ", "1]\n"},
          Row{"x = {", "a%: \"b\", ", "}\n"}, Row{"", "x[\"a%\"] = d[\"b%\"]\n", ""}}) {
        const auto cost = [&](int n) {
            const auto text = before + repeated(n, each) + after;
            return ulsp::test::steps_of([&] {
                (void)test::extract("python", text, parse::LanguageRegistry::builtin(),
                                    test::kParseAnything);
            });
        };
        EXPECT_LE(ulsp::test::growth(cost, 60), ulsp::test::linear) << before << each;
    }
}

} // namespace
