// What is asked of each name in a text costs the text, not the text a name, in steps (steps.hpp):
// a string of one long path, brackets nobody shuts, one name in every function of a file.
#include "analysis/extract/code_words.hpp"
#include "analysis/extract/python_arms.hpp"
#include "analysis/parse/c_auto.hpp"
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

TEST(TextSteps, ACAutoIsReadOnTheWay) {
    for (const std::string one : {"auto ", "auto a[", "auto a[1] = {\n", "auto it = 1;\n"}) {
        const auto cost = [&](int n) {
            const auto text = repeated(n, one);
            return ulsp::test::steps_of([&] { (void)parse::c_autos(text); });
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

/// A module of as many blocks as types: that of each is found by its name.
TEST(TextSteps, ABlockThatAddsToATypeComparesItWithNoOther) {
    const auto cost = [](int n) {
        const auto text = repeated(n, "struct T%;\n") + repeated(n, "impl Shop for Far% {}\n");
        return ulsp::test::steps_of([&] {
            (void)test::extract("rust", text, parse::LanguageRegistry::builtin(),
                                test::kParseAnything);
        });
    };
    EXPECT_LE(ulsp::test::growth(cost, 1000), ulsp::test::linear);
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

/// `if A: run = 1; run()` again and again: what each read finds is told from what the others do.
TEST(TextSteps, AReadInAnArmLooksUpWhatStandsAboveIt) {
    constexpr std::uint32_t length = 20; // of an arm
    const auto cost = [](int n) {
        extract::FileFacts facts;
        facts.strings = extract::kIfArm;
        const extract::StrRef label{0, static_cast<std::uint32_t>(facts.strings.size())};
        std::vector<extract::TopBinding> binds;
        std::vector<std::uint32_t> reads;
        for (std::uint32_t at = 0; at < length * static_cast<std::uint32_t>(n); at += length) {
            facts.literals.label.push_back(label);
            facts.literals.value.push_back({});
            facts.literals.range.push_back({.bytes = {at, at + length}, .start_col = 4});
            binds.push_back({.end = at + 8, .begin = at + 2, .column = 4});
            reads.push_back(at + 10);
        }
        const extract::PythonArms arms(facts);
        const std::vector<std::string> by(reads.size(), "go");
        return ulsp::test::steps_of([&] { (void)arms.words(binds, reads, by); });
    };
    EXPECT_LE(ulsp::test::growth(cost, 300), ulsp::test::linear);
}

} // namespace
