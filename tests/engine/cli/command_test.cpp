// The command table and its one parser: flags with and without values, defaults,
// alternatives, and errors that name the word, the nearest right one and the fix.
#include "engine/cli/command.hpp"
#include "engine/core/units.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <set>
#include <sstream>
#include <utility>

namespace ulsp::cli {
namespace {

using Args = std::vector<std::string_view>;

struct Refusal {
    std::string problem;
    std::string fix;
    std::string command;
};

Refusal refusal(const Args& args) {
    try {
        static_cast<void>(parse(args));
    } catch (const UsageError& e) {
        return {e.problem(), e.fix(), e.command() == nullptr ? "" : e.command()->name()};
    }
    ADD_FAILURE() << "accepted";
    return {};
}

TEST(EngineCliParse, AValueFollowsItsFlagOrAnEqualsSign) {
    const auto a = parse(Args{"search", "x", "--limit", "5", "y", "--json"});
    EXPECT_EQ(a.command->verb, "search");
    EXPECT_EQ(a.positional, (std::vector<std::string>{"x", "y"}));
    EXPECT_EQ(a.number("--limit"), 5U);
    EXPECT_TRUE(a.has("--json"));
    EXPECT_EQ(parse(Args{"search", "--limit=7", "x"}).number("--limit"), 7U);
    EXPECT_EQ(parse(Args{"sg", "a = b", "--lang=ruby", "--rewrite=x=y"}).text("--rewrite"), "x=y");
}

TEST(EngineCliParse, WhatIsNotGivenIsTheTablesDefault) {
    const auto a = parse(Args{"impact", "x"});
    EXPECT_FALSE(a.has("--depth"));
    EXPECT_EQ(a.value("--depth"), std::nullopt);
    EXPECT_EQ(a.number("--depth"), 3U);
    EXPECT_THROW(static_cast<void>(a.number("--nope")), core::InvariantError);
}

TEST(EngineCliParse, TwoDashesEndTheFlagsAndOneIsStdin) {
    const auto a = parse(Args{"search", "--", "--json", "-h"});
    EXPECT_EQ(a.positional, (std::vector<std::string>{"--json", "-h"}));
    EXPECT_FALSE(a.has("--json"));
    EXPECT_EQ(parse(Args{"trace", "-"}).positional, std::vector<std::string>{"-"});
    EXPECT_EQ(parse(Args{"impact", "--diff", "-"}).text("--diff"), "-");
}

TEST(EngineCliParse, HelpIsAskedForInEveryWayPeopleTry) {
    for (const Args& args : {Args{"--help"}, Args{"-h"}, Args{"help"}}) {
        EXPECT_TRUE(parse(args).help) << args.front();
        EXPECT_EQ(parse(args).topic, "") << args.front();
    }
    for (const Args& args : {Args{"cache", "prune", "--help"}, Args{"cache", "prune", "-h"},
                             Args{"help", "cache", "prune"}}) {
        EXPECT_TRUE(parse(args).help);
        EXPECT_EQ(parse(args).topic, "cache prune");
    }
    EXPECT_EQ(parse(Args{"cache", "--help"}).topic, "cache") << "every command of the verb";
    EXPECT_TRUE(parse(Args{"path", "--help"}).help) << "before its operands are asked for";
}

TEST(EngineCliParse, AnUnknownWordComesWithTheNearestRightOne) {
    EXPECT_EQ(refusal({}).problem, "no command given");
    EXPECT_EQ(refusal({"serach"}).fix, "did you mean `search`?");
    EXPECT_EQ(refusal({"frobnicate"}).fix, "`ulsp --help` lists them");
    EXPECT_EQ(refusal({"structural_search"}).fix, "the command is `ulsp sg`");
    EXPECT_EQ(refusal({"trace-to-symbols"}).fix, "the command is `ulsp trace`");
    EXPECT_EQ(refusal({"cache", "prnue"}).fix, "did you mean `prune`?");
    EXPECT_EQ(refusal({"cache"}).problem, "`cache` needs to know what");
    const auto flag = refusal({"search", "x", "--limt", "3"});
    EXPECT_EQ(flag.problem, "`search` has no option '--limt'");
    EXPECT_EQ(flag.fix, "did you mean `--limit`?");
    EXPECT_EQ(flag.command, "search") << "whose usage line follows";
    EXPECT_NE(refusal({"search", "x", "--jsonl"}).fix.find("--json"), std::string::npos);
    EXPECT_NE(refusal({"--json", "status"}).fix.find("ulsp <command> --json"), std::string::npos);
}

TEST(EngineCliParse, AWordOfAnotherToolComesWithTheCommandThatDoesThat) {
    EXPECT_EQ(refusal({"callers"}).fix, "that is `ulsp relations <symbol>`");
    EXPECT_EQ(refusal({"callers", "Store.get", "--limit", "3"}).fix,
              "that is `ulsp relations Store.get --limit 3`");
    EXPECT_EQ(refusal({"refs", "operator bool"}).fix, "that is `ulsp relations 'operator bool'`");
    EXPECT_EQ(refusal({"find", "Store"}).fix, "that is `ulsp search Store`");
    EXPECT_EQ(refusal({"version"}).fix, "that is `ulsp --version`");
    const auto bare = refusal({});
    EXPECT_NE(bare.fix.find("`ulsp init`"), std::string::npos) << bare.fix;
    EXPECT_NE(bare.fix.find("`ulsp explore <question or names>`"), std::string::npos) << bare.fix;
    EXPECT_NE(bare.fix.find("`ulsp --help`"), std::string::npos) << bare.fix;
}

TEST(EngineCliParse, AFlagOnlyAnotherCommandTakesNamesThatCommand) {
    EXPECT_EQ(refusal({"search", "x", "--rebuild"}).fix, "it is an option of `index`");
}

TEST(EngineCliParse, NoDaemonIsRefusedByNameWhereNothingUsesTheDaemon) {
    const auto r = refusal({"search", "x", "--no-daemon"});
    EXPECT_EQ(r.problem, "`search` does not take --no-daemon");
    EXPECT_NE(r.fix.find("never uses the daemon"), std::string::npos);
    EXPECT_TRUE(parse(Args{"serve", "--mcp", "--no-daemon"}).has("--no-daemon"));
}

// What a script passes when its variable is not set.
TEST(EngineCliParse, AnEmptyPathOrOperandIsRefused) {
    EXPECT_EQ(refusal({"status", "--root", ""}).problem, "--root is empty");
    EXPECT_EQ(refusal({"init", "--base="}).fix, "write --base <dir>");
    EXPECT_EQ(refusal({"sync", ""}).problem, "<path> is empty");
    EXPECT_EQ(refusal({"affected", "a.ts", ""}).problem, "<file> is empty");
    EXPECT_EQ(parse(Args{"sg", "log($X)", "--lang", "go", "--rewrite", ""}).text("--rewrite"), "")
        << "deletes each match";
    for (const Command& c : commands()) {
        for (const Flag& f : c.flags) {
            EXPECT_EQ(f.type == Value::path, f.value == "<dir>" || f.value == "<file>")
                << c.name() << " " << f.name;
        }
    }
}

TEST(EngineCliParse, AValueIsCheckedAgainstItsTypeRangeAndChoices) {
    EXPECT_EQ(refusal({"search", "x", "--limit", "zero"}).problem, "--limit is 'zero'");
    EXPECT_EQ(refusal({"search", "x", "--limit", "0"}).fix, "write a whole number, 1 or more");
    EXPECT_EQ(refusal({"search", "x", "--limit", "-3"}).problem, "--limit is '-3'");
    EXPECT_EQ(refusal({"path", "a", "b", "--k", "6"}).fix, "write a whole number from 1 to 5");
    EXPECT_EQ(refusal({"search", "x", "--limit"}).problem, "--limit needs a value");
    EXPECT_EQ(refusal({"search", "x", "--limit", "--json"}).problem,
              "--limit needs a value, and --json is an option");
    EXPECT_EQ(refusal({"search", "x", "--json=1"}).problem, "--json takes no value");
    EXPECT_EQ(refusal({"map", "--mode", "tree"}).problem, "--mode is 'tree'");
    EXPECT_NE(refusal({"cache", "prune", "--older-than", "30"}).fix.find("30d"), std::string::npos)
        << "a bare number is no duration";
    EXPECT_NE(refusal({"service", "install", "--memory-high", "lots"}).problem.find("lots"),
              std::string::npos);
    EXPECT_EQ(refusal({"search", "x", "--limit", "1", "--limit", "2"}).problem,
              "--limit is given twice: '1' and '2'");
    EXPECT_EQ(parse(Args{"install", "--client", "zed", "--client", "codex"}).values("--client"),
              (std::vector<std::string>{"zed", "codex"}));
}

TEST(EngineCliParse, OperandsAreCountedAndNamed) {
    EXPECT_EQ(refusal({"search"}).problem, "`search` needs <query>");
    EXPECT_EQ(refusal({"path", "a"}).problem, "`path` needs <to>");
    EXPECT_EQ(refusal({"path", "a", "b", "c"}).problem, "unexpected 'c'");
    EXPECT_EQ(refusal({"completions", "tcsh"}).problem, "<shell> is 'tcsh'");
    EXPECT_NE(refusal({"init", "a", "--root", "b"}).problem.find("given twice"), std::string::npos);
}

TEST(EngineCliParse, OneOfAGroupOfAlternativesIsGiven) {
    EXPECT_EQ(refusal({"serve"}).problem, "`serve` needs one of --mcp, --lsp");
    EXPECT_EQ(refusal({"serve", "--lsp", "--mcp"}).problem, "--mcp and --lsp exclude each other");
}

TEST(EngineCliTable, EveryRowIsWhole) {
    std::set<std::string> names;
    for (const Command& c : commands()) {
        EXPECT_TRUE(names.insert(c.name()).second) << c.name() << " is there twice";
        EXPECT_FALSE(c.group.empty()) << c.name();
        EXPECT_FALSE(c.summary.empty()) << c.name();
        EXPECT_FALSE(c.summary.ends_with('.')) << c.name();
        EXPECT_FALSE(c.examples.empty()) << c.name();
        for (std::size_t i = 0; i < c.operands.size(); ++i) {
            EXPECT_FALSE(c.operands[i].help.empty()) << c.name() << " <" << c.operands[i].name;
            EXPECT_TRUE(!c.operands[i].many || i + 1 == c.operands.size()) << c.name();
            EXPECT_TRUE(!c.operands[i].required || i == 0 || c.operands[i - 1].required)
                << c.name();
        }
        std::set<std::string_view> flags;
        for (const Flag& f : c.flags) {
            const std::string where = c.name() + " " + std::string(f.name);
            EXPECT_TRUE(f.name.starts_with("--") && flags.insert(f.name).second) << where;
            EXPECT_NE(f.help.empty(), f.refused.empty()) << where;
            // A refused flag is listed nowhere, so nothing spells its value.
            EXPECT_TRUE(!f.refused.empty() || f.value.empty() == (f.type == Value::none)) << where;
        }
    }
}

// "exactly one of these" and "this one always" cannot both be.
TEST(EngineCliTable, AnAlternativeIsNotRequiredByItself) {
    for (const Command& c : commands()) {
        for (const Flag& f : c.flags) {
            EXPECT_FALSE(f.required && !f.group.empty()) << c.name() << " " << f.name;
        }
    }
}

// A default is a value of its flag's own type, and an example a command that parses:
// neither can be wrong in the table and right in the binary.
TEST(EngineCliTable, EveryDefaultAndExampleParses) {
    for (const Command& c : commands()) {
        for (const Flag& f : c.flags) {
            const std::string where = c.name() + " " + std::string(f.name);
            if (f.fallback.empty()) {
                continue;
            }
            if (!f.choices.empty()) {
                EXPECT_NE(std::ranges::find(f.choices, f.fallback), f.choices.end()) << where;
            }
            if (f.type == Value::count &&
                f.fallback.find_first_not_of("0123456789") == std::string_view::npos) {
                const auto n = std::stoul(std::string(f.fallback));
                EXPECT_TRUE(n >= f.min && n <= f.max) << where;
            } else if (f.type == Value::duration) {
                EXPECT_NO_THROW(static_cast<void>(core::parse_duration(f.fallback, "default", {})))
                    << where;
            } else if (f.type == Value::size) {
                EXPECT_NO_THROW(static_cast<void>(core::parse_size(f.fallback, "default")))
                    << where;
            }
        }
        for (const std::string_view example : c.examples) {
            // The shell's part (a pipe before, a redirection after) is not ulsp's.
            const auto start = example.find("ulsp ");
            ASSERT_NE(start, std::string_view::npos) << example;
            std::istringstream line(std::string(example.substr(start + 5)));
            std::vector<std::string> words;
            std::string quoted;
            for (std::string word; line >> word;) {
                if (quoted.empty() && (word == ">" || word == "|")) {
                    break;
                }
                quoted += (quoted.empty() ? "" : " ") + word;
                if (std::ranges::count(quoted, '\'') % 2 == 0) {
                    std::erase(quoted, '\'');
                    words.push_back(std::exchange(quoted, {}));
                }
            }
            const Args args(words.begin(), words.end());
            try {
                EXPECT_EQ(parse(args).command, &c) << example;
            } catch (const UsageError& e) {
                ADD_FAILURE() << example << ": " << e.what();
            }
        }
    }
}

TEST(EngineCliHelp, TheOverviewNamesEveryCommandAndEveryExitCode) {
    const std::string text = help_text("");
    for (const Command& c : commands()) {
        EXPECT_NE(text.find(c.name()), std::string::npos) << c.name();
    }
    for (const ExitCode& code : exit_codes()) {
        EXPECT_NE(
            text.find(std::to_string(static_cast<int>(code.code)) + " " + std::string(code.status)),
            std::string::npos)
            << code.status;
    }
}

TEST(EngineCliHelp, ACommandsHelpHasItsFlagsDefaultsAndExitCodes) {
    for (const Command& c : commands()) {
        const std::string text = help_text(c.name());
        EXPECT_TRUE(text.starts_with(usage_line(c) + "\n")) << text;
        for (const Flag& f : c.flags) {
            EXPECT_EQ(text.find(f.name) == std::string::npos, !f.refused.empty())
                << c.name() << " " << f.name;
        }
        for (const std::string_view example : c.examples) {
            EXPECT_NE(text.find(example), std::string::npos) << c.name();
        }
    }
    const std::string search = help_text("search");
    EXPECT_NE(search.find("(default: 20)"), std::string::npos) << search;
    EXPECT_NE(help_text("cache").find("cache prune"), std::string::npos);
    EXPECT_THROW(static_cast<void>(help_text("serach")), UsageError);
}

// A composed usage line names every flag; one written by hand may say [options], and
// neither names a flag the command does not take.
TEST(EngineCliHelp, AUsageLineNamesOnlyTheCommandsFlags) {
    for (const Command& c : commands()) {
        const std::string line = usage_line(c);
        for (const Flag& f : c.flags) {
            EXPECT_TRUE(!c.usage.empty() || !f.refused.empty() ||
                        line.find(f.name) != std::string::npos)
                << line;
        }
        for (auto at = line.find("--"); at != std::string::npos; at = line.find("--", at + 2)) {
            const auto end = line.find_first_not_of("abcdefghijklmnopqrstuvwxyz-", at);
            EXPECT_TRUE(c.takes(line.substr(at, end - at))) << line;
        }
    }
}

TEST(EngineCliCompletions, EveryShellCompletesEveryCommandAndFlag) {
    for (const std::string_view shell : {"bash", "zsh", "fish"}) {
        const std::string script = completions(shell);
        for (const Command& c : commands()) {
            EXPECT_NE(script.find(c.verb), std::string::npos) << shell << " " << c.name();
            for (const Flag& f : c.flags) {
                const auto word = shell == "fish" ? f.name.substr(2) : f.name;
                EXPECT_TRUE(!f.refused.empty() || script.find(word) != std::string::npos)
                    << shell << " " << c.name() << " " << f.name;
            }
        }
    }
}

} // namespace
} // namespace ulsp::cli
