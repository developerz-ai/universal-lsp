#include "lsp_navigation_fixture.hpp"

namespace ulsp::test {
namespace {

class LspCrossFamilyFallback : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "pkg/cross_family.py", "family_collision = 1\n");
        spit(repo() / "pkg/cross_family_source.py", "def source():\n    return family_collision\n");
        copy_tree(fs::path(ULSP_POLYGLOT_FIXTURE).parent_path() / "python-navigation", repo());
        LspNavigation::SetUp();
    }
};

TEST_F(LspCrossFamilyFallback, PythonFindsOnlyTheCrossFilePythonDefinition) {
    const auto routing = uri("pkg/cross_family_source.py");
    open(routing, slurp(repo() / "pkg/cross_family_source.py"), "python");
    const Reply r = request("textDocument/definition", at(routing, 1, 14));
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_EQ(locations(r), (std::vector<Loc>{{"pkg/cross_family.py", 0, 0}})) << dump(r);
}

class LspPythonParameterFallback : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "pkg/parameter_scope.py", "def render(response_field, obj):\n"
                                                "    print(response_field)\n"
                                                "    print(obj . response_field)\n"
                                                "def clone(obj):\n"
                                                "    return obj.response_field\n"
                                                "import missing_module\n"
                                                "def recurse(tags, obj):\n"
                                                "    recurse(tags=1)\n"
                                                "    missing_module.tags()\n"
                                                "    obj.tags()\n"
                                                "    return tags\n");
        spit(repo() / "pkg/another_scope.py", "def unrelated(response_field):\n    pass\n");
        LspNavigation::SetUp();
    }
};

TEST_F(LspPythonParameterFallback, AnAttributeDoesNotFindParametersByName) {
    const auto source = uri("pkg/parameter_scope.py");
    open(source, slurp(repo() / "pkg/parameter_scope.py"), "python");
    EXPECT_EQ(locations(request("textDocument/definition", at(source, 1, 12))),
              (std::vector<Loc>{{"pkg/parameter_scope.py", 0, 11}}));
    EXPECT_TRUE(locations(request("textDocument/definition", at(source, 2, 19))).empty());
    EXPECT_TRUE(locations(request("textDocument/definition", at(source, 4, 16))).empty());
    EXPECT_EQ(locations(request("textDocument/definition", at(source, 8, 20))), std::vector<Loc>{});
    EXPECT_EQ(locations(request("textDocument/definition", at(source, 9, 9))), std::vector<Loc>{});
}

class LspKeywordArguments : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "pkg/keyword_calls.py", "def f(tags):\n    return tags\n"
                                              "def g(tags):\n    pass\n"
                                              "tags = 0\n"
                                              "def call(tags):\n"
                                              "    f(tags=tags)\n"
                                              "    g(tags=tags)\n"
                                              "    missing(tags=tags)\n");
        LspNavigation::SetUp();
    }
};

TEST_F(LspKeywordArguments, KeywordNavigationUsesTheOwningCall) {
    const auto calls = uri("pkg/keyword_calls.py");
    open(calls, slurp(repo() / "pkg/keyword_calls.py"), "python");
    EXPECT_EQ(locations(request("textDocument/definition", at(calls, 6, 7))),
              (std::vector<Loc>{{"pkg/keyword_calls.py", 0, 6}}));
    EXPECT_EQ(locations(request("textDocument/definition", at(calls, 6, 12))),
              (std::vector<Loc>{{"pkg/keyword_calls.py", 5, 9}}));
    EXPECT_EQ(locations(request("textDocument/definition", at(calls, 7, 7))),
              (std::vector<Loc>{{"pkg/keyword_calls.py", 2, 6}}));
    EXPECT_TRUE(locations(request("textDocument/definition", at(calls, 8, 13))).empty());

    const auto refs = request("textDocument/references",
                              R"({"textDocument":{"uri":")" + calls + R"("},"position":)" +
                                  position(0, 6) + R"(,"context":{"includeDeclaration":false}})");
    ASSERT_EQ(refs.error(), 0) << refs.message();
    EXPECT_EQ(locations(refs),
              (std::vector<Loc>{{"pkg/keyword_calls.py", 1, 11}, {"pkg/keyword_calls.py", 6, 6}}));

    const auto rename =
        request("textDocument/rename", R"({"textDocument":{"uri":")" + calls + R"("},"position":)" +
                                           position(0, 6) + R"(,"newName":"options"})");
    // The parameter, its read, and the keyword of the call that is proven to be its own.
    ASSERT_EQ(rename.error(), 0) << dump(rename);
    EXPECT_EQ(edited_places(rename), (std::vector<Loc>{{"pkg/keyword_calls.py", 0, 6},
                                                       {"pkg/keyword_calls.py", 1, 11},
                                                       {"pkg/keyword_calls.py", 6, 6}}));
}

class LspAttributeOfABase : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "pkg/bases.py", "class Declares:\n    scheme: object\n"
                                      "class Assigns:\n    def __init__(self):\n"
                                      "        self.scheme = 1\n");
        spit(repo() / "pkg/built.py", "from pkg.bases import Assigns, Declares\n"
                                      "class Basic(Declares):\n    def __init__(self):\n"
                                      "        self.scheme = 1\n    def go(self):\n"
                                      "        return self.scheme\n"
                                      "class Digest(Assigns):\n    def __init__(self):\n"
                                      "        self.scheme = 2\n");
        LspNavigation::SetUp();
        built_ = uri("pkg/built.py");
        open(built_, slurp(repo() / "pkg/built.py"), "python");
    }

    std::vector<Loc> renamed(std::uint32_t line, std::uint32_t character) {
        const auto r = request("textDocument/rename",
                               R"({"textDocument":{"uri":")" + built_ + R"("},"position":)" +
                                   position(line, character) + R"(,"newName":"kind"})");
        EXPECT_EQ(r.error(), 0) << dump(r);
        return edited_places(r);
    }

    std::string built_;
};

// Its body says what the attribute is: the assignment here is a use of that.
TEST_F(LspAttributeOfABase, OneThatItDeclaresIsMeantWhereItIsAssigned) {
    const std::vector<Loc> declared{{"pkg/bases.py", 1, 4}};
    EXPECT_EQ(locations(request("textDocument/definition", at(built_, 3, 14))), declared);
    EXPECT_EQ(locations(request("textDocument/definition", at(built_, 5, 22))), declared);
    const auto refs = request("textDocument/references",
                              R"({"textDocument":{"uri":")" + built_ + R"("},"position":)" +
                                  position(3, 14) + R"(,"context":{"includeDeclaration":true}})");
    ASSERT_EQ(refs.error(), 0) << refs.message();
    EXPECT_EQ(locations(refs),
              (std::vector<Loc>{
                  {"pkg/bases.py", 1, 4}, {"pkg/built.py", 3, 13}, {"pkg/built.py", 5, 20}}));
    EXPECT_EQ(renamed(3, 14),
              (std::vector<Loc>{
                  {"pkg/bases.py", 1, 4}, {"pkg/built.py", 3, 13}, {"pkg/built.py", 5, 20}}));
}

// Both assign it: each is a definition, and one attribute of the object.
TEST_F(LspAttributeOfABase, OneThatBothAssignIsRenamedInBoth) {
    EXPECT_EQ(locations(request("textDocument/definition", at(built_, 8, 14))),
              (std::vector<Loc>{{"pkg/built.py", 8, 13}}));
    EXPECT_EQ(renamed(8, 14), (std::vector<Loc>{{"pkg/bases.py", 4, 13}, {"pkg/built.py", 8, 13}}));
}

class LspConstructorKeywords : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "pkg/tills.py", "class Till:\n"
                                      "    def __init__(self, limit):\n"
                                      "        self.most = limit\n"
                                      "class Small(Till):\n"
                                      "    pass\n");
        spit(repo() / "pkg/shop.py", "from pkg.tills import Small, Till\n"
                                     "from pkg import tills\n"
                                     "def open_all():\n"
                                     "    Till(limit=1)\n"
                                     "    Small(limit=2)\n"
                                     "    tills.Till(limit=3)\n"
                                     "    missing(limit=4)\n");
        LspNavigation::SetUp();
    }
};

// The callers have an edge to the class they name, and none to the method that takes it.
TEST_F(LspConstructorKeywords, LeadToWhatTheInitializerTakesAndBack) {
    const auto shop = uri("pkg/shop.py");
    const auto tills = uri("pkg/tills.py");
    open(shop, slurp(repo() / "pkg/shop.py"), "python");
    open(tills, slurp(repo() / "pkg/tills.py"), "python");
    const std::vector<Loc> limit{{"pkg/tills.py", 1, 23}};
    EXPECT_EQ(locations(request("textDocument/definition", at(shop, 3, 10))), limit);
    EXPECT_EQ(locations(request("textDocument/definition", at(shop, 4, 11))), limit);
    EXPECT_EQ(locations(request("textDocument/definition", at(shop, 5, 16))), limit);
    EXPECT_TRUE(locations(request("textDocument/definition", at(shop, 6, 13))).empty());
    const auto refs = request("textDocument/references",
                              R"({"textDocument":{"uri":")" + tills + R"("},"position":)" +
                                  position(1, 23) + R"(,"context":{"includeDeclaration":false}})");
    ASSERT_EQ(refs.error(), 0) << refs.message();
    EXPECT_EQ(locations(refs), (std::vector<Loc>{{"pkg/shop.py", 3, 9},
                                                 {"pkg/shop.py", 4, 10},
                                                 {"pkg/shop.py", 5, 15},
                                                 {"pkg/tills.py", 2, 20}}));
}

/// `shop` has a `Till` of its own, beside the one it imports under another name.
class LspPythonImports : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "store/__init__.py", "from .tills import Till as Till\n");
        spit(repo() / "store/tills.py", "class Till:\n    pass\n");
        spit(repo() / "store/parts/__init__.py", "");
        spit(repo() / "store/parts/coins.py", "def mint():\n    pass\n");
        spit(repo() / "store/shop.py", "from store.tills import Till as Base\n"
                                       "from store import tills, Till as Handed\n"
                                       "from .parts import coins\n"
                                       "import store.parts.coins as money\n"
                                       "from lib import Till as Theirs\n"
                                       "class Till:\n"
                                       "    pass\n"
                                       "def run(tills_, mint):\n"
                                       "    Base()\n"
                                       "    Handed()\n"
                                       "    tills.Till()\n"
                                       "    coins.mint()\n"
                                       "    money.mint()\n"
                                       "    tills_.coins()\n");
        LspNavigation::SetUp();
        shop_ = uri("store/shop.py");
        open(shop_, slurp(repo() / "store/shop.py"), "python");
    }

    std::vector<Loc> definition(std::uint32_t line, std::uint32_t character) {
        const auto reply = request("textDocument/definition", at(shop_, line, character));
        EXPECT_EQ(reply.error(), 0) << reply.message();
        return reply.result().is_null() ? std::vector<Loc>{} : locations(reply);
    }

    std::string shop_;
    const std::vector<Loc> till_{{"store/tills.py", 0, 6}};
    const std::vector<Loc> tills_{{"store/tills.py", 0, 0}};
    const std::vector<Loc> coins_{{"store/parts/coins.py", 0, 0}};
};

TEST_F(LspPythonImports, ANameLeadsToWhatTheModuleHasNotToItsNamesakeHere) {
    EXPECT_EQ(definition(0, 24), till_); // `Till` of `import Till as Base`
    EXPECT_EQ(definition(0, 32), till_); // `Base`
    EXPECT_EQ(definition(8, 5), till_);  // `Base()`
    EXPECT_EQ(definition(1, 25), till_); // through the package's own import
    EXPECT_EQ(definition(9, 6), till_);
    EXPECT_TRUE(definition(4, 17).empty()); // of a library: not this file's `Till`
}

class LspPythonLibraryNamesake : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "app/store.py", "class Till:\n    pass\n");
        spit(repo() / "app/main.py", "import store\nfrom app import store as ours\n");
        LspNavigation::SetUp();
    }
};

TEST_F(LspPythonLibraryNamesake, ALibraryIsNotTheModuleOfItsNameHere) {
    const auto main = uri("app/main.py");
    open(main, slurp(repo() / "app/main.py"), "python");
    EXPECT_TRUE(locations(request("textDocument/definition", at(main, 0, 8))).empty());
    EXPECT_EQ(locations(request("textDocument/definition", at(main, 1, 17))),
              (std::vector<Loc>{{"app/store.py", 0, 0}}));
}

TEST_F(LspPythonImports, AModuleIsItsFile) {
    EXPECT_EQ(definition(0, 12), tills_); // `store.tills`, at its last name
    EXPECT_EQ(definition(0, 5), (std::vector<Loc>{{"store/__init__.py", 0, 0}}));
    EXPECT_EQ(definition(1, 19), tills_); // `from store import tills`
    EXPECT_EQ(definition(10, 5), tills_); // `tills.Till()`
    EXPECT_EQ(definition(2, 7), (std::vector<Loc>{{"store/parts/__init__.py", 0, 0}}));
    EXPECT_EQ(definition(2, 20), coins_);
    EXPECT_EQ(definition(3, 20), coins_); // `import store.parts.coins as money`
    EXPECT_EQ(definition(3, 30), coins_);
    EXPECT_EQ(definition(12, 5), coins_);
    EXPECT_TRUE(definition(4, 6).empty()); // `lib` is not here
    EXPECT_TRUE(definition(13, 12).empty()) << "a member of some value is no module";
}

/// `bank` takes names from the files beside it, one of them in a function alone, and `use` from it.
class LspPythonPackage : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "bank/__init__.py", "from .till import till\n"
                                          "import bank.impl as tools\n"
                                          "from lib import parts\n"
                                          "from . import coins\n"
                                          "try:\n"
                                          "    from .fast import run\n"
                                          "except ImportError:\n"
                                          "    from .slow import run\n"
                                          "def load():\n"
                                          "    from .tills import Till\n"
                                          "    return Till\n");
        spit(repo() / "bank/till.py", "def till():\n    pass\n");
        spit(repo() / "bank/tills.py", "class Till:\n    pass\n");
        spit(repo() / "bank/tills.pyi", "class Till: ...\n");
        spit(repo() / "bank/impl.py", "def tools():\n    pass\n");
        spit(repo() / "bank/parts.py", "");
        spit(repo() / "bank/coins.py", "");
        spit(repo() / "bank/fast.py", "def run():\n    pass\n");
        spit(repo() / "bank/slow.py", "def run():\n    pass\n");
        spit(repo() / "ledger.py", "def total():\n    pass\n");
        spit(repo() / "bank/deep.py", "from ...ledger import total as summed\n");
        spit(repo() / "use.py", "from bank import Till as Base\n"
                                "from bank import tools as kit\n"
                                "from bank import till as make\n"
                                "from bank import parts as pieces\n"
                                "from bank import run as go\n"
                                "from bank import coins as money\n"
                                "import bank.tills, bank.slow as slowly\n"
                                "slowly.run()\n"
                                "from bank import parts\n");
        LspNavigation::SetUp();
        for (const std::string path : {"use.py", "bank/deep.py"}) {
            open(uri(path), slurp(repo() / path), "python");
        }
    }

    std::vector<Loc> definition(const std::string& path, std::uint32_t line,
                                std::uint32_t character) {
        const auto reply = request("textDocument/definition", at(uri(path), line, character));
        EXPECT_EQ(reply.error(), 0) << reply.message();
        return reply.result().is_null() ? std::vector<Loc>{} : locations(reply);
    }
};

TEST_F(LspPythonPackage, WhatAFunctionOfItImportsIsNoNameOfIt) {
    EXPECT_EQ(definition("use.py", 0, 18), std::vector<Loc>{});
    EXPECT_EQ(definition("use.py", 0, 26), std::vector<Loc>{});
}

TEST_F(LspPythonPackage, AModuleThatItImportsWholeIsTheFile) {
    EXPECT_EQ(definition("use.py", 1, 18), (std::vector<Loc>{{"bank/impl.py", 0, 0}}));
}

TEST_F(LspPythonPackage, WhatItImportsIsNearerThanTheFileOfThatName) {
    EXPECT_EQ(definition("use.py", 2, 18), (std::vector<Loc>{{"bank/till.py", 0, 4}}));
    EXPECT_EQ(definition("use.py", 3, 18), std::vector<Loc>{}) << "it is the library's";
    EXPECT_EQ(definition("use.py", 8, 18), std::vector<Loc>{}) << "nor by its own name";
    EXPECT_EQ(definition("use.py", 5, 18), (std::vector<Loc>{{"bank/coins.py", 0, 0}}));
}

TEST_F(LspPythonPackage, OfTwoImportsOfOneNameBothAreNamed) {
    EXPECT_EQ(definition("use.py", 4, 18),
              (std::vector<Loc>{{"bank/fast.py", 0, 4}, {"bank/slow.py", 0, 4}}));
}

TEST_F(LspPythonPackage, EachModuleOfAStatementIsItsOwn) {
    const std::vector<Loc> slow{{"bank/slow.py", 0, 0}};
    EXPECT_EQ(definition("use.py", 6, 25), slow); // `bank.slow`, behind `bank.tills`
    EXPECT_EQ(definition("use.py", 6, 33), slow); // `slowly`
    EXPECT_EQ(definition("use.py", 7, 2), slow);
    EXPECT_EQ(definition("use.py", 7, 8), (std::vector<Loc>{{"bank/slow.py", 0, 4}}));
}

TEST_F(LspPythonPackage, AnImportFromAboveTheWorkspaceLeadsNowhere) {
    EXPECT_EQ(definition("bank/deep.py", 0, 9), std::vector<Loc>{});  // `ledger`
    EXPECT_EQ(definition("bank/deep.py", 0, 23), std::vector<Loc>{}); // `total`
}

// The index has the import at the source, as Python runs it.
TEST_F(LspPythonPackage, AModuleWithAStubBesideItIsItsSource) {
    EXPECT_EQ(definition("use.py", 6, 13), (std::vector<Loc>{{"bank/tills.py", 0, 0}}));
}

/// `bill` is written for its types alone: no program here has the code.
class LspPythonStub : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "mint/__init__.py", "");
        spit(repo() / "mint/bill.pyi", "def total() -> int: ...\n");
        spit(repo() / "mint/coin/__init__.pyi", "def stamp() -> int: ...\n");
        spit(repo() / "mint/note.py", "");
        spit(repo() / "mint/note/__init__.pyi", "");
        spit(repo() / "mint/use.py", "from .bill import total\nfrom .coin import stamp\n"
                                     "from . import bill\nfrom . import note\nbill.total()\n");
        LspNavigation::SetUp();
    }
};

TEST_F(LspPythonStub, IsWhereAnImportLeadsThatHasNoOther) {
    const auto use = uri("mint/use.py");
    open(use, slurp(repo() / "mint/use.py"), "python");
    const auto definition = [&](std::uint32_t line, std::uint32_t character) {
        return locations(request("textDocument/definition", at(use, line, character)));
    };
    const std::vector<Loc> bill{{"mint/bill.pyi", 0, 0}};
    EXPECT_EQ(definition(0, 7), bill);
    EXPECT_EQ(definition(2, 15), bill);
    EXPECT_EQ(definition(4, 1), bill);
    EXPECT_EQ(definition(0, 19), (std::vector<Loc>{{"mint/bill.pyi", 0, 4}}));
    EXPECT_EQ(definition(1, 7), (std::vector<Loc>{{"mint/coin/__init__.pyi", 0, 0}}));
    EXPECT_EQ(definition(3, 15), (std::vector<Loc>{{"mint/note.py", 0, 0}})) << "it is run";
}

class LspKeywordReceiverCollision : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "keyword_owner.py", "def f(tags):\n    return tags\n");
        spit(repo() / "keyword_caller.py", "import keyword_owner\nimport missing_module\n"
                                           "def use():\n"
                                           "    keyword_owner.f(tags=1)\n"
                                           "    missing_module.f(tags=2)\n");
        LspNavigation::SetUp();
    }
};

TEST_F(LspKeywordReceiverCollision, AKeywordCannotBorrowAnotherReceiversCallProof) {
    const auto caller = uri("keyword_caller.py");
    const auto callee = uri("keyword_owner.py");
    open(caller, slurp(repo() / "keyword_caller.py"), "python");
    const auto on_disk = repo() / "keyword_owner.py";
    const auto original = slurp(on_disk);
    spit(on_disk, "# inserted before the indexed parameter\n" + original);
    EXPECT_TRUE(locations(request("textDocument/definition", at(caller, 3, 21))).empty());
    spit(on_disk, original);
    open(callee, original, "python");
    EXPECT_EQ(locations(request("textDocument/definition", at(caller, 3, 21))),
              (std::vector<Loc>{{"keyword_owner.py", 0, 6}}));
    EXPECT_TRUE(locations(request("textDocument/definition", at(caller, 4, 22))).empty());
    const auto refs = request("textDocument/references",
                              R"({"textDocument":{"uri":")" + callee + R"("},"position":)" +
                                  position(0, 6) + R"(,"context":{"includeDeclaration":false}})");
    EXPECT_EQ(locations(refs),
              (std::vector<Loc>{{"keyword_caller.py", 3, 20}, {"keyword_owner.py", 1, 11}}));
    const auto expect_dirty_callee_rejected = [&](const std::string& text, std::int64_t version) {
        notify("textDocument/didChange", R"({"textDocument":{"uri":")" + callee +
                                             R"(","version":)" + std::to_string(version) +
                                             R"(},"contentChanges":[{"text":)" + json_string(text) +
                                             "}]}");
        (void)request("textDocument/documentSymbol",
                      R"({"textDocument":{"uri":")" + callee + R"("}})");
        EXPECT_TRUE(locations(request("textDocument/definition", at(caller, 3, 21))).empty())
            << text;
    };
    expect_dirty_callee_rejected("def f(tags=0, /, **kw):\n    return tags\n", 2);
    expect_dirty_callee_rejected("def f(tags):\n    return tags\nf = lambda **kw: 0\n", 3);
}

// One edge is of all that `use` calls `f`, and proven of one place alone. The label of the other
// was written with the parameter, and its name led to the function.
TEST_F(LspKeywordReceiverCollision, AProofIsOfThePlaceThatItIsAbout) {
    const auto caller = uri("keyword_caller.py");
    open(caller, slurp(repo() / "keyword_caller.py"), "python");
    const auto owner = uri("keyword_owner.py");
    open(owner, slurp(repo() / "keyword_owner.py"), "python");
    const auto refusal =
        request("textDocument/rename", R"({"textDocument":{"uri":")" + owner + R"("},"position":)" +
                                           position(0, 6) + R"(,"newName":"marks"})");
    EXPECT_NE(refusal.error(), 0);
    EXPECT_NE(refusal.message().find("keyword_caller.py:5"), std::string::npos)
        << refusal.message();
    EXPECT_EQ(refusal.message().find("keyword_caller.py:4"), std::string::npos)
        << refusal.message();
    notify("textDocument/didChange",
           R"({"textDocument":{"uri":")" + caller + R"(","version":2},"contentChanges":[{"text":)" +
               json_string("import keyword_owner\ndef use():\n    keyword_owner.f(tags=1)\n") +
               "}]}");
    const auto whole =
        request("textDocument/rename", R"({"textDocument":{"uri":")" + owner + R"("},"position":)" +
                                           position(0, 6) + R"(,"newName":"marks"})");
    EXPECT_EQ(whole.error(), 0) << whole.message();
}

TEST_F(LspCrossFamilyFallback, PythonDefinitionIgnoresSameNameInOtherLanguages) {
    const auto routing = uri("pkg/routing.py");
    open(routing, slurp(repo() / "pkg/routing.py"), "python");
    // `tags` at line 13, column 23. YAML, a Markdown heading and TOML all
    // define `tags`; only the Python def may answer.
    const Reply r = request("textDocument/definition", at(routing, 12, 23));
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_EQ(locations(r), (std::vector<Loc>{{"pkg/routing.py", 3, 0}})) << dump(r);
}

TEST_F(LspCrossFamilyFallback, PythonDefinitionIgnoresSameNameFromYamlAndMarkdown) {
    const auto routing = uri("pkg/routing.py");
    open(routing, slurp(repo() / "pkg/routing.py"), "python");
    // `API_TOKEN` is a Python constant, a YAML env key and a Markdown heading.
    // A Python definition request must not return either non-Python location.
    const Reply r = request("textDocument/definition", at(routing, 16, 11));
    ASSERT_EQ(r.error(), 0) << r.message();
    ASSERT_TRUE(r.result().is_array()) << dump(r);
    EXPECT_EQ(locations(r), (std::vector<Loc>{{"pkg/routing.py", 4, 0}})) << dump(r);
}

TEST_F(LspCrossFamilyFallback, UnresolvedPythonReferenceDoesNotFallBackToOtherLanguages) {
    const auto routing = uri("pkg/routing.py");
    open(routing, slurp(repo() / "pkg/routing.py"), "python");
    // `missing_symbol` has no Python definition, but a Markdown heading of
    // that name is indexed. The exact-name fallback must not guess it.
    const Reply r = request("textDocument/definition", at(routing, 20, 11));
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_TRUE(r.result().elements().empty()) << dump(r);
}

} // namespace
} // namespace ulsp::test
