// The names of a type that Python writes in quotes: each is a reference at its place in the file,
// so that a rename writes it and an answer shows its line.
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

/// The references of `text`, below an import of the names in it: `name@byte`, in order.
std::string named(std::string_view text) {
    const std::string import = "from kit import A, B, C, Till, \u00c9t\n";
    const auto file = import + std::string(text);
    const auto facts = test::extract("python", file);
    std::map<std::size_t, std::string> out;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        const auto [begin, end] = facts.refs.range[r].bytes;
        const auto name = facts.str(facts.refs.name[r]);
        if (begin >= import.size()) {
            EXPECT_EQ(file.substr(begin, end - begin), name) << text;
            out[begin] = std::string(name) + "@" + std::to_string(begin - import.size());
        }
    }
    std::string all;
    for (const auto& [at, name] : out) {
        all += (all.empty() ? "" : " ") + name;
    }
    return all;
}

TEST(QuotedTypes, HaveTheirNamesWhereTheyStand) {
    EXPECT_EQ(named("x: \"Till\"\n"), "Till@4");
    EXPECT_EQ(named("x: \"Till | None\"\n"), "Till@4");
    EXPECT_EQ(named("x:" + std::string(97, ' ') + "\"Till\"\n"), "Till@100");
    EXPECT_EQ(named("x: \"A | Till\"\n"), "A@4 Till@8");
    EXPECT_EQ(named("x: 'dict[\"A\", \"Till | B\"]'\n"), "A@10 Till@15 B@22");
    EXPECT_EQ(named("x: \"\"\"Till\"\"\"\n"), "Till@6");
    EXPECT_EQ(named("def f(x: \"A\", y: \"B\") -> \"C\": ...\n"), "A@10 B@18 C@26");
    EXPECT_EQ(named("def f(\n    x:\n\"A | B\"): ...\n"), "A@15 B@19");
    EXPECT_EQ(named("x: \\\n\"Till\"\n"), "Till@6");
    EXPECT_EQ(named("x \\\n  : \\\r\n  \"A\"\ndef f() -> \\\n    \"B\": ...\n"), "A@14 B@35");
    EXPECT_EQ(named("x: list[ # A\n  \"A\", # B\n  \"B\" ]\nd[0]: \"C\"\n"), "A@16 B@27 C@39");
    EXPECT_EQ(named("# \u00e9\u00e9\r\nx: \"\u00c9t | Till\"\r\n"), "\u00c9t@12 Till@18");
}

/// Lines and columns come of the tree, which is not the file's.
TEST(QuotedTypes, HaveTheirNamesOnTheirLines) {
    const auto facts = test::extract("python", "def f(\n    x: \"A\",\n    y:\n\"B\"): ...\n");
    std::string places;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        const auto& at = facts.refs.range[r];
        places += std::string(facts.str(facts.refs.name[r])) + "@" + std::to_string(at.start_line) +
                  ":" + std::to_string(at.start_col) + " ";
    }
    EXPECT_EQ(places, "A@1:8 B@3:1 ");
}

TEST(QuotedTypes, AreReadInTheProgramOfADocument) {
    const std::string text = "It's so:\n\n```python\nx: \"list[Till]\"\n```\n";
    const auto facts = test::extract("markdown", text);
    std::string names;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        names += std::string(facts.str(facts.refs.name[r])) + " ";
    }
    EXPECT_NE(names.find("Till "), std::string::npos) << names;
}

TEST(QuotedTypes, AreNoOtherStrings) {
    for (const std::string_view text : {
             "x = \"Till\"\n",
             "x: dict = {a: \"Till\", \"b\": \"Till\"}\n",
             "f(\"Till\", a=\"Till\")\n",
             "x = [\"Till\", (\"Till\", \"Till\")]\n",
             "x = d[\"Till\"]\n",
             "x = lambda a: \"Till\"\n",
             "class D:\n    \"Till\"\n",
             "class D: \"Till\"\n",
             "x: Literal[\"Till\", \"Till\"]\n",
             "x: typing.Literal[\"Till\", \"Till\"]\n",
             "x: typing . Literal[\"Till\"]\n",
             "x: typing. \\\n  Literal[\"Till\"]\n",
             "x: Annotated[int, \"Till\", \"Till\"]\n",
             "from typing import Literal as L\nx: L[\"Till\", \"Till\"]\n",
             "from typing import Literal as L\nx: 'L[\"Till\"] | None'\n",
             "def f():\n    from typing import Literal as L\n    x: L[\"Till\"]\n",
             "from typing import (\n    Any,\n    Annotated as Said,\n    Literal \\\n  as L,\n)\n"
             "x: Said[int, \"Till\"]\ny: L[\"Till\"]\n",
             "x: \"a Till\"\n",
             "x: \"note: Till\"\n",
             "x: \"\"\n",
             "x: \"Till = 1\"\n",
             "x: \"Till\\n\"\n",
             "x: f\"{'Till'}\"\n",
             "x: \"Till\" \"Till\"\n",
             "x: int = \"Till\"\n",
             "type D = \"Till\"\n",
         }) {
        EXPECT_EQ(named(text).find("Till"), std::string::npos) << text;
    }
}

/// Only an import gives it the name, and only where that is known.
TEST(QuotedTypes, AreInWhatNoImportCallsALiteral) {
    for (const std::string_view text : {
             "# Literal as L\nL = list\nx: L[\"Till\"]\n",
             "\"\"\"\nfrom typing import Literal as L\n\"\"\"\nx: L[\"Till\"]\n",
             "# Annotated as L\nclass L[T, U]: ...\nx: L[int, \"Till\"]\n",
             "def f():\n    from typing import Literal as L\nx: L[\"Till\"]\n",
         }) {
        EXPECT_NE(named(text).find("Till"), std::string::npos) << text;
    }
}

/// `L` is a class of its own, whatever its name has in it.
TEST(QuotedTypes, AreInWhatOnlyEndsAsALiteralDoes) {
    for (const std::string_view of : {"OurLiteral as L", "LiteralList as L", "Literal, L"}) {
        const auto text = "from lib import " + std::string(of) + "\nx: L[\"Till\"]\n";
        EXPECT_NE(named(text).find("Till"), std::string::npos) << text;
    }
}

} // namespace
