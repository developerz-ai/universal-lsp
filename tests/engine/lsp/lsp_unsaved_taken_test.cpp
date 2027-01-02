// A new name that something else has, while documents show what nobody saved: what stands beside
// the renamed one is told by the texts as they are, not as the index read them.
#include "lsp_unsaved_fixture.hpp"

#include <string>

namespace ulsp::test {
namespace {

class LspTaken : public LspBuffers {
protected:
    void free_for(const Loc& from, const std::string& name) {
        const auto& [path, line, character] = from;
        const Reply r = rename(from, name);
        EXPECT_EQ(r.error(), 0) << path << ":" << line + 1 << ": " << r.message();
    }

    void taken_for(const Loc& from, const std::string& name, const std::string& place) {
        const Reply r = rename(from, name);
        EXPECT_NE(r.error(), 0) << dump(r);
        const auto why = r.message();
        EXPECT_NE(why.find("is something else there already"), std::string::npos) << why;
        EXPECT_NE(why.find("/" + place), std::string::npos) << why;
    }

private:
    Reply rename(const Loc& from, const std::string& name) {
        const auto& [path, line, character] = from;
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + uri(path) +
                                                  R"("},"position":)" + position(line, character) +
                                                  R"(,"newName":")" + name + R"("})");
    }
};

/// Nobody opened `cove/base.py` and `cove/mid.py`.
class LspTakenByABase : public LspTaken {
protected:
    void SetUp() override {
        spit(repo() / "cove/base.py", "class Base:\n    def fetch(self):\n        return 1\n");
        spit(repo() / "cove/low.py", "from cove.mid import Mid\n\n\nclass Low(Mid):\n"
                                     "    def stow(self):\n        return 4\n");
        show({{"cove/till.py", "from cove.base import Base\n\n\nclass Till(Base):\n"
                               "    def load(self):\n        return 2\n"},
              {"cove/free.py", "from cove.base import Base\n\n\nclass Free:\n"
                               "    def haul(self):\n        return 3\n"},
              {"cove/mid.py", "from cove.base import Base\n\n\nclass Mid:\n    pass\n"},
              {"cove/use.py", "from cove.low import Low\n\n\ndef use(low: Low):\n"
                              "    return low.stow()\n"}});
    }
};

TEST_F(LspTakenByABase, NotOnceTheBaseIsTakenAway) {
    taken_for(spot("cove/till.py", "load"), "fetch", "cove/base.py:2");
    edit("cove/till.py", "class Till(Base)", "class Till");
    free_for(spot("cove/till.py", "load"), "fetch");
}

TEST_F(LspTakenByABase, StillWhileTheTextSaysTheBase) {
    edit("cove/till.py", "class Till", "# said\nclass Till");
    taken_for(spot("cove/till.py", "load"), "fetch", "cove/base.py:2");
    // Half typed: nothing tells what `Base` is, and the name is there.
    edit("cove/till.py", "import Base", "imprt Base");
    taken_for(spot("cove/till.py", "load"), "fetch", "cove/base.py:2");
}

TEST_F(LspTakenByABase, OnceTheBaseIsTyped) {
    free_for(spot("cove/free.py", "haul"), "fetch");
    edit("cove/free.py", "class Free", "class Free(Base)");
    taken_for(spot("cove/free.py", "haul"), "fetch", "cove/base.py:2");
}

// Both methods are in files that nobody opened: the class between them was given the base.
TEST_F(LspTakenByABase, OnceATypeBetweenThemIsGivenTheBase) {
    free_for(spot("cove/use.py", "stow"), "fetch");
    edit("cove/mid.py", "class Mid", "class Mid(Base)");
    taken_for(spot("cove/use.py", "stow"), "fetch", "cove/base.py:2");
}

/// Java: `fetch()` of a till is the private one then, which has less access than that of the base.
class LspTakenByAPrivateOne : public LspTaken {
protected:
    void SetUp() override {
        spit(repo() / "shop/Base.java", "package shop;\nclass Base {\n  int fetch() { return 1; }\n"
                                        "  private int keep() { return 2; }\n}\n");
        show({{"shop/Till.java",
               "package shop;\nclass Till {\n  private int load() { return 3; }\n}\n"}});
    }
};

TEST_F(LspTakenByAPrivateOne, OfAClassThatWasGivenTheBase) {
    edit("shop/Till.java", "class Till", "class Till extends Base");
    taken_for(spot("shop/Till.java", "load"), "fetch", "shop/Base.java:3");
    free_for(spot("shop/Till.java", "load"), "keep");
}

/// What a package has in another file, which every file of it sees by the bare name.
class LspTakenInThePackage : public LspTaken {
protected:
    void SetUp() override {
        spit(repo() / "go.mod", "module x\n");
        spit(repo() / "till/b.go", "package till\n\nfunc fetch() int { return 2 }\n");
        spit(repo() / "bank/c.go", "package bank\n\nfunc stow() int { return 2 }\n");
        spit(repo() / "shop/Chest.java", "package shop;\nclass Chest {\n}\n");
        show({{"till/a.go", "package till\n\nfunc load() int { return 1 }\n"},
              {"till/d.go", "package till\n\nfunc Use() int { return 1 }\n"},
              {"shop/Till.java", "package shop;\nclass Till {\n}\n"}});
    }
};

TEST_F(LspTakenInThePackage, ForAFunctionThatWasTyped) {
    edit("till/d.go", "func Use", "func late() int { return 3 }\n\nfunc Use");
    taken_for(spot("till/d.go", "late"), "fetch", "till/b.go:3");
    free_for(spot("till/d.go", "late"), "stow");
}

TEST_F(LspTakenInThePackage, ByAFunctionThatWasTyped) {
    edit("till/d.go", "func Use", "func late() int { return 3 }\n\nfunc Use");
    taken_for(spot("till/a.go", "load"), "late", "till/d.go:3");
}

TEST_F(LspTakenInThePackage, ForATypeThatWasTyped) {
    edit("shop/Till.java", "{\n}", "{\n}\nclass Late {\n}");
    taken_for(spot("shop/Till.java", "Late"), "Chest", "shop/Chest.java:2");
}

/// `__load` of a class of Python is `_Till__load` to all but its own code.
class LspSeenByItsClass : public LspTaken {
protected:
    void SetUp() override {
        show({{"cove/till.py", "class Till:\n    def load(self):\n        return self.load()\n"}});
    }

    void unseen_in(const Loc& from, const std::string& place) {
        EXPECT_EQ(renamed(from, "__load"), std::nullopt);
        const auto& [path, line, character] = from;
        const auto why = request("textDocument/rename",
                                 R"({"textDocument":{"uri":")" + uri(path) + R"("},"position":)" +
                                     position(line, character) + R"(,"newName":"__load"})")
                             .message();
        EXPECT_NE(why.find("`_Till__load` to all but the code of Till"), std::string::npos) << why;
        EXPECT_NE(why.find("/" + place), std::string::npos) << why;
    }
};

TEST_F(LspSeenByItsClass, IsRefusedForAUseInAFileThatWasNeverSaved) {
    const auto load = spot("cove/till.py", "load");
    EXPECT_EQ(renamed(load, "__load"), all_of("load")) << refusal(load);
    create("cove/low.py", "from cove.till import Till\n\n\nclass Low(Till):\n"
                          "    def more(self):\n        return self.load()\n");
    unseen_in(load, "cove/low.py:6");
}

TEST_F(LspSeenByItsClass, IsRefusedForAMethodThatWasTyped) {
    edit("cove/till.py", "def load", "def stow(self):\n        return 2\n\n    def load");
    edit("cove/till.py", "return self.load()",
         "return self.load()\n\n\ndef go(till: Till):\n    return till.stow()");
    unseen_in(spot("cove/till.py", "stow"), "cove/till.py:10");
}

} // namespace
} // namespace ulsp::test
