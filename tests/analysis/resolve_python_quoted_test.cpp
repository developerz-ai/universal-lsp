// A type in quotes, `till: "Till | None"`, means what it means without them: the same edges, and as
// sure of them. Python reads its text in the module, once somebody asks.
#include "edge_cases.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>

namespace {

using namespace ulsp::analysis;

struct Quoted {
    const char* what;
    std::string written;
    std::string means;
    /// How sure it is that `go` calls Till.load (EdgeCase::expected).
    std::string load;
};

void PrintTo(const Quoted& q, std::ostream* out) {
    *out << q.what;
}

using Files = std::map<std::string, std::string>;

Files with(const std::string& type) {
    return {{"kit.py", "class Till:\n    def open(self):\n        return 1\n\n"
                       "    def load(self):\n        return 1\n\n\n"
                       "class Note:\n    def load(self):\n        return 3\n"},
            {"main.py",
             "import typing\n"
             "from typing import Annotated, Callable, Literal, Optional, Union\n\n"
             "import kit\nfrom kit import Note, Till\n\n\n"
             "def made(one: " +
                 type + ", *more: " + type + ") -> " + type +
                 ":\n    one.open()\n    return one\n\n\n"
                 "def go(at: " +
                 type +
                 "):\n    if isinstance(at, Till):\n        return 5\n    return at.load()\n\n\n"
                 "class Shop:\n    held: " +
                 type + "\n\n    def run(self):\n        self.held.open()\n"}};
}

std::string edges(const Files& files) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, files);
    return test::reference_edges(g);
}

class PythonQuoted : public ::testing::TestWithParam<Quoted> {};

TEST_P(PythonQuoted, MeansWhatItDoesWithoutTheQuotes) {
    const auto& q = GetParam();
    const auto files = with(q.written);
    EXPECT_EQ(edges(files), edges(with(q.means))) << q.written;
    EXPECT_EQ(test::edge({q.what, files, "main.py:go", "kit.py:Till.load", q.load}), q.load);
}

INSTANTIATE_TEST_SUITE_P(
    ATypeIn, PythonQuoted,
    ::testing::Values(
        Quoted{"a name", "\"Till\"", "Till", "certain"},
        Quoted{"or none", "\"Till | None\"", "Till | None", "certain"},
        Quoted{"one of two", "\"Till | Note\"", "Till | Note", "candidate"},
        Quoted{"an optional", "\"Optional[Till]\"", "Optional[Till]", "certain"},
        Quoted{"a list", "\"list[Till]\"", "list[Till]", "candidate"},
        Quoted{"of a module", "\"kit.Till\"", "kit.Till", "certain"},
        Quoted{"by its module", "\"typing.Optional[kit.Till]\"", "typing.Optional[kit.Till]",
               "candidate"},
        Quoted{"the second of a map", "\"dict[str, Till]\"", "dict[str, Till]", "candidate"},
        Quoted{"what is called", "\"Callable[[Till], None]\"", "Callable[[Till], None]", "none"},
        Quoted{"of other quotes", "'Till | None'", "Till | None", "certain"},
        Quoted{"of three quotes", "\"\"\"Till | None\"\"\"", "Till | None", "certain"},
        Quoted{"a part alone", "Optional[\"Till\"]", "Optional[Till]", "certain"},
        Quoted{"a part of two", "list[\"Till | None\"]", "list[Till | None]", "candidate"},
        Quoted{"one in another", "'list[\"Till\"]'", "list[Till]", "candidate"},
        Quoted{"two in another", "'Union[\"Till\", \"Note\"]'", "Union[Till, Note]", "candidate"},
        Quoted{"what is said of it is no type", "Annotated[\"Till\", \"Note\"]",
               "Annotated[Till, 1]", "certain"},
        Quoted{"nor in quotes", "'Annotated[Till, \"Note\"]'", "Annotated[Till, 1]", "certain"},
        Quoted{"a value", "Literal[\"Till\"]", "Literal[1]", "none"},
        Quoted{"a value in quotes", "'Literal[\"Till\"]'", "Literal[1]", "none"},
        Quoted{"a value by its module", "typing.Literal[\"Till\"]", "typing.Literal[1]",
               "candidate"},
        Quoted{"a sentence, as unknown as what is no type", "\"any Till of ours\"", "1",
               "candidate"},
        Quoted{"half of a type", "\"Optional[Till\"", "1", "candidate"}));

/// One that is `A` or `N` was taken for an `A`, and is an `N` where the check has gone.
TEST(PythonQuotedUnion, IsNoneOfItsPartsForCertain) {
    const Files files{{"main.py", "class A:\n    def load(self):\n        return 1\n\n\n"
                                  "class N:\n    def load(self):\n        return 3\n\n\n"
                                  "def go(d: \"A | N\"):\n    if isinstance(d, A):\n"
                                  "        return 5\n    return d.load()\n"}};
    for (const std::string to : {"A", "N"}) {
        EXPECT_EQ(test::edge({"", files, "main.py:go", "main.py:" + to + ".load", ""}), "candidate")
            << to;
    }
}

/// Without the quotes what stands in the brackets may be the key of a map. In them it is a type.
TEST(PythonQuotedPart, IsATypeWhereOnlyTheQuotesSayIt) {
    for (const std::string type : {"typing.Optional[\"Till\"]", "typing.List['Till']"}) {
        const auto files = with(type);
        const auto found = edges(files);
        EXPECT_NE(found.find("main.py:made -references[resolved]-> kit.py:Till\n"),
                  std::string::npos)
            << type << "\n in\n"
            << found;
        EXPECT_EQ(test::edge({"", files, "main.py:go", "kit.py:Till.load", ""}), "candidate")
            << type;
    }
}

/// The name that is given the type may stand in parentheses: `(till): "Till" = make()`.
TEST(PythonQuotedPart, IsATypeBehindAnyTarget) {
    for (const std::string target : {"till", "(till)", "( till ) ", "all[0]", "all.till"}) {
        const Files files{{"kit.py", "class Till:\n    pass\n"},
                          {"main.py", "from kit import Till\n\n\ndef go(all):\n    " + target +
                                          ": \"Till\" = make()\n"}};
        EXPECT_EQ(test::edge({"", files, "main.py:go", "kit.py:Till", ""}), "certain") << target;
    }
}

/// What a function has of that name is not what the text means.
TEST(PythonQuotedName, IsTheModulesAndNoLocal) {
    const auto of = [](const std::string& type) {
        return Files{{"kit.py", "class Till:\n    pass\n"},
                     {"main.py", "from kit import Till\n\n\ndef go(Till, at: " + type +
                                     "):\n    return at\n"}};
    };
    EXPECT_EQ(test::edge({"", of("\"Till\""), "main.py:go", "kit.py:Till", ""}), "certain");
    EXPECT_EQ(edges(of("\"Till\"")), edges(of("Till")));
    EXPECT_EQ(edges(of("\"Till | None\"")), edges(of("Till | None")));
}

TEST(PythonQuotedName, BetweenTwoIsTheLast) {
    const Files files{{"kit.py", "class Till:\n    pass\n"},
                      {"main.py", "from kit import Till\n\n\n"
                                  "def go(at: \"Till | None\"):\n    return at\n"
                                  "\n\nclass Till:\n    pass\n"}};
    EXPECT_EQ(test::edge({"", files, "main.py:go", "main.py:Till", ""}), "certain");
    EXPECT_EQ(test::edge({"", files, "main.py:go", "kit.py:Till", ""}), "none");
}

} // namespace
