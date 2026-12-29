// A name that a package hands on whole (`from .tills import *`), and what every method says of a
// name in an import statement: the jump went where the others did not look, so a hover showed the
// class that is called so here, and a rename of that one wrote the statement.
#include "lsp_navigation_fixture.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class LspPythonStar : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "shop/__init__.py", "from lib import *\n"
                                          "from .tills import *\n"
                                          "from .deep import *\n");
        spit(repo() / "shop/tills.py", "class Till:\n    pass\ndef mint():\n    pass\n"
                                       "def _low():\n    pass\n");
        spit(repo() / "shop/deep/__init__.py", "from .er import *\nfrom shop import *\n");
        spit(repo() / "shop/deep/er.py", "def far():\n    pass\n");
        spit(repo() / "shop/coins.py", "");
        spit(repo() / "two/__init__.py", "from .a import *\nfrom .b import *\n");
        spit(repo() / "two/a.py", "def both():\n    pass\n");
        spit(repo() / "two/b.py", "def both():\n    pass\n");
        spit(repo() / "other.py", "class Till:\n    pass\ndef mint():\n    pass\n"
                                  "def far():\n    pass\ndef _low():\n    pass\n");
        spit(repo() / "use.py", "from shop import Till as Base, mint\n"
                                "from shop import far as away\n"
                                "from two import both as either\n"
                                "from shop import coins, _low as low\n"
                                "import shop\n"
                                "class Till(Base):\n"
                                "    pass\n"
                                "def run():\n"
                                "    Base()\n"
                                "    mint()\n"
                                "    away()\n"
                                "def own():\n"
                                "    Till()\n"
                                "def through():\n"
                                "    shop.Till()\n");
        LspNavigation::SetUp();
        use_ = uri("use.py");
        open(use_, slurp(repo() / "use.py"), "python");
    }

    std::vector<Loc> definition(std::uint32_t line, std::uint32_t character) {
        const auto reply = request("textDocument/definition", at(use_, line, character));
        EXPECT_EQ(reply.error(), 0) << reply.message();
        return reply.result().is_null() ? std::vector<Loc>{} : locations(reply);
    }

    std::string hover(std::uint32_t line, std::uint32_t character) {
        const auto reply = request("textDocument/hover", at(use_, line, character));
        EXPECT_EQ(reply.error(), 0) << reply.message();
        return reply.result().is_null()
                   ? std::string{}
                   : std::string(reply.result().require("contents").require("value").as_string());
    }

    std::vector<Loc> references(std::uint32_t line, std::uint32_t character) {
        const auto reply =
            request("textDocument/references", R"({"textDocument":{"uri":")" + use_ +
                                                   R"("},"position":)" + position(line, character) +
                                                   R"(,"context":{"includeDeclaration":true}})");
        EXPECT_EQ(reply.error(), 0) << reply.message();
        return locations(reply);
    }

    Reply rename(const std::string& path, std::uint32_t line, std::uint32_t character) {
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + uri(path) +
                                                  R"("},"position":)" + position(line, character) +
                                                  R"(,"newName":"Drawer"})");
    }

    std::vector<Loc> edits(const Reply& renamed, const std::vector<std::string>& paths) const {
        std::vector<Loc> out;
        for (const auto& path : paths) {
            const auto there = renamed.result().require("changes").field(uri(path));
            if (!there.present()) {
                continue;
            }
            for (const auto& edit : there.elements()) {
                const auto start = edit.require("range").require("start");
                out.emplace_back(path, start.require("line").as_uint32(),
                                 start.require("character").as_uint32());
            }
        }
        std::ranges::sort(out);
        return out;
    }

    std::string use_;
    const std::vector<Loc> till_{{"shop/tills.py", 0, 6}};
    const std::vector<Loc> far_{{"shop/deep/er.py", 0, 4}};
};

TEST_F(LspPythonStar, ANameThatAPackageHandsOnWholeLeadsToItsDefinition) {
    EXPECT_EQ(definition(0, 18), till_); // `Till` of `import Till as Base`
    EXPECT_EQ(definition(0, 26), till_); // `Base`
    EXPECT_EQ(definition(5, 12), till_);
    EXPECT_EQ(definition(8, 5), till_);
    EXPECT_EQ(definition(14, 10), till_);                                      // `shop.Till()`
    EXPECT_EQ(definition(0, 32), (std::vector<Loc>{{"shop/tills.py", 2, 4}})); // not `other`'s
    EXPECT_EQ(definition(1, 18), far_); // a star of a star, and one that comes back
    EXPECT_EQ(definition(10, 5), far_);
}

TEST_F(LspPythonStar, WhatNoStarHandsOnIsNotFollowed) {
    EXPECT_EQ(definition(3, 18), (std::vector<Loc>{{"shop/coins.py", 0, 0}}));
    EXPECT_EQ(definition(3, 25), std::vector<Loc>{}) << "`_low` without an `__all__`";
}

TEST_F(LspPythonStar, OfTwoStarsThatHaveItTheLastIsNamed) {
    const std::vector<Loc> last{{"two/b.py", 0, 4}};
    EXPECT_EQ(definition(2, 17), last);
    EXPECT_EQ(definition(2, 25), last);
    EXPECT_EQ(hover(2, 17).find("not proven"), std::string::npos) << hover(2, 17);
}

TEST_F(LspPythonStar, HoverAndReferencesMeanWhatTheJumpDoes) {
    for (const auto& [line, character] : {std::pair{0U, 18U}, {0U, 26U}, {8U, 5U}}) {
        EXPECT_EQ(hover(line, character), "```python\nclass Till:\n```")
            << line << ":" << character;
        EXPECT_EQ(
            references(line, character),
            (std::vector<Loc>{
                {"shop/tills.py", 0, 6}, {"use.py", 5, 11}, {"use.py", 8, 4}, {"use.py", 14, 9}}))
            << line << ":" << character;
    }
    EXPECT_EQ(references(5, 7), (std::vector<Loc>{{"use.py", 5, 6}, {"use.py", 12, 4}}));
    EXPECT_EQ(hover(3, 18), "") << "a module has no signature";
}

// `from shop import Drawer as Base` would import nothing.
TEST_F(LspPythonStar, ARenameOfTheNamesakeLeavesTheImport) {
    const auto renamed = rename("use.py", 5, 7);
    ASSERT_EQ(renamed.error(), 0) << renamed.message();
    EXPECT_EQ(edits(renamed, {"use.py", "shop/tills.py", "other.py"}),
              (std::vector<Loc>{{"use.py", 5, 6}, {"use.py", 12, 4}}));
}

TEST_F(LspPythonStar, ARenameFromTheImportIsTheModulesAndWritesTheImport) {
    const auto renamed = rename("use.py", 0, 18);
    ASSERT_EQ(renamed.error(), 0) << renamed.message();
    EXPECT_EQ(edits(renamed, {"use.py", "shop/tills.py", "other.py"}),
              (std::vector<Loc>{{"shop/tills.py", 0, 6}, {"use.py", 0, 17}, {"use.py", 14, 9}}));
}

TEST_F(LspPythonStar, AnAliasIsNoNameToRenameTheDefinitionBy) {
    const auto renamed = rename("use.py", 8, 5);
    EXPECT_NE(renamed.error(), 0) << dump(renamed);
    EXPECT_NE(renamed.message().find("`Base` is what an import calls `Till`"), std::string::npos)
        << renamed.message();
}

/// `mine` has a `run` and then takes all of a file with another; the one `late` takes a library may
/// bring again; that of `ours` stands below its star, and the star of `gone` below a library's.
class LspPythonStarBelow : public LspPythonStar {
protected:
    void SetUp() override {
        const std::string run = "def run():\n    pass\n";
        spit(repo() / "mine/__init__.py", run + "from .impl import *\n");
        spit(repo() / "mine/impl.py", run);
        spit(repo() / "late/__init__.py", "from .impl import *\nfrom lib import *\n");
        spit(repo() / "late/impl.py", run);
        spit(repo() / "ours/__init__.py", "from .impl import *\n" + run);
        spit(repo() / "ours/impl.py", run);
        spit(repo() / "gone/__init__.py", "from lib import run\nfrom .impl import *\n");
        spit(repo() / "gone/impl.py", run);
        spit(repo() / "below.py", "from mine import run as one\nfrom late import run as two\n"
                                  "from ours import run as three\none()\ntwo()\nthree()\n"
                                  "from gone import run as four\nfour()\n");
        LspPythonStar::SetUp();
        use_ = uri("below.py");
        open(use_, slurp(repo() / "below.py"), "python");
    }
};

TEST_F(LspPythonStarBelow, TheOneThatRunsLastIsMeant) {
    const auto leads = [&](std::vector<std::pair<std::uint32_t, std::uint32_t>> places,
                           const Loc& to) {
        for (const auto& [line, character] : places) {
            EXPECT_EQ(definition(line, character), std::vector<Loc>{to})
                << line << ":" << character;
            EXPECT_EQ(hover(line, character).find("not proven"), std::string::npos)
                << hover(line, character);
        }
    };
    leads({{0, 18}, {0, 26}, {3, 1}}, {"mine/impl.py", 0, 4});
    leads({{2, 18}, {2, 26}, {5, 1}}, {"ours/__init__.py", 1, 4});
    leads({{6, 18}, {6, 26}, {7, 1}}, {"gone/impl.py", 0, 4});
}

TEST_F(LspPythonStarBelow, WhatALibraryMayBringAgainIsNotProven) {
    for (const auto& [line, character] : {std::pair{1U, 18U}, {1U, 26U}, {4U, 1U}}) {
        EXPECT_EQ(definition(line, character), (std::vector<Loc>{{"late/impl.py", 0, 4}}))
            << line << ":" << character;
        EXPECT_NE(hover(line, character).find("not proven"), std::string::npos)
            << hover(line, character);
    }
}

class LspPythonRebound : public LspPythonStar {
protected:
    void SetUp() override {
        spit(repo() / "above.py", "try:\n    from fast import pack\nexcept ImportError:\n"
                                  "    def pack():\n        pass\n\npack()\n");
        spit(repo() / "below.py", "def wrap():\n    pass\n\ntry:\n    from fast import wrap\n"
                                  "except ImportError:\n    pass\n\nwrap()\n");
        spit(repo() / "parts.py", "from session.kinds import session as base\nimport lib.session\n"
                                  "def session():\n    return base()\nsession()\n");
        spit(repo() / "typed.py", "from other import Till\n\ndef line(till: Till):\n"
                                  "    return till\n\nclass Drawer(Till):\n    pass\n\n"
                                  "class Till:\n    pass\n");
        LspPythonStar::SetUp();
        for (const std::string path : {"above.py", "below.py", "parts.py", "typed.py"}) {
            open(uri(path), slurp(repo() / path), "python");
        }
    }
};

// As a type checker reads it: looked up once the module is there. A base is where it stands.
TEST_F(LspPythonRebound, AnAnnotationIsTheClassTheModuleHasInTheEnd) {
    use_ = uri("typed.py");
    EXPECT_EQ(definition(2, 16), (std::vector<Loc>{{"typed.py", 8, 6}}));
    EXPECT_EQ(definition(5, 14), (std::vector<Loc>{{"other.py", 0, 6}}));
}

// `from fast import Drawer` is an import that fails, and then no `pack` is defined.
TEST_F(LspPythonRebound, ANameThatALibraryMayBringIsNotRenamed) {
    for (const auto& [path, line] : {std::pair{"above.py", 3U}, {"below.py", 0U}}) {
        const auto renamed = rename(path, line, line == 0 ? 4 : 8);
        EXPECT_NE(renamed.error(), 0) << path << dump(renamed);
        EXPECT_NE(renamed.message().find("not proven to mean this symbol"), std::string::npos)
            << renamed.message();
    }
}

TEST_F(LspPythonRebound, WhatAModuleIsCalledIsNoUseOfTheFunctionHere) {
    const auto renamed = rename("parts.py", 2, 5);
    ASSERT_EQ(renamed.error(), 0) << renamed.message();
    EXPECT_EQ(edits(renamed, {"parts.py"}),
              (std::vector<Loc>{{"parts.py", 2, 4}, {"parts.py", 4, 0}}));
}

} // namespace
} // namespace ulsp::test
