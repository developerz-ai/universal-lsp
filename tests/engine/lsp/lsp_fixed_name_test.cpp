// An editor offers no rename of a name that the language gives its meaning, neither when it asks
// whether there is one nor when it sends it.
#include "lsp_navigation_fixture.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

struct Pointed {
    std::string path;
    std::string language;
    std::string text;
    std::uint32_t line;
    std::uint32_t character;
    std::string said; // in both refusals
};

class LspFixedName : public LspNavigation {
protected:
    Reply ask(const std::string& method, const Pointed& at, const std::string& more = "") {
        return request("textDocument/" + method, R"({"textDocument":{"uri":")" + uri(at.path) +
                                                     R"("},"position":)" +
                                                     position(at.line, at.character) + more + "}");
    }

    void index(const std::vector<Pointed>& all) {
        for (const auto& each : all) {
            spit(repo() / each.path, each.text);
        }
        settle_index();
        for (const auto& each : all) {
            open(uri(each.path), each.text, each.language);
        }
    }
};

TEST_F(LspFixedName, IsRefusedBothWhenAskedAndWhenSent) {
    const std::string makes = "is the language's name for the constructor of Till";
    const std::string runs = "is run by code that does not write its name";
    const std::vector<Pointed> all{
        {"till/a.ts", "typescript",
         "export class Till {\n  constructor(public n: number) {}\n}\nexport const t = new "
         "Till(1);\n",
         1, 4, makes},
        {"till/a.py", "python", "class Till:\n    def __init__(self, n):\n        self.n = n\n", 1,
         10, makes},
        {"till/a.rb", "ruby", "class Till\n  def initialize(n)\n  end\nend\n", 1, 8, makes},
        {"till/a.php", "php", "<?php\nclass Till {\n  function __construct($n) {}\n}\n", 2, 13,
         makes},
        {"till/a.kt", "kotlin", "class Till {\n  constructor(n: Int)\n}\n", 1, 4, makes},
        {"till/a.swift", "swift", "class Till {\n  init(n: Int) {}\n}\n", 1, 3, makes},
        {"till/a.go", "go", "package main\n\nfunc init() {}\n\nfunc main() {}\n", 2, 6, runs},
        {"till/a.c", "c", "int main(void) { return 0; }\n", 0, 5, runs},
        {"till/a.rs", "rust", "fn main() {}\n", 0, 4, runs},
    };
    index(all);
    for (const auto& each : all) {
        const auto prepared = ask("prepareRename", each);
        EXPECT_NE(prepared.error(), 0) << each.path;
        const auto sent = ask("rename", each, R"(,"newName":"zork")");
        EXPECT_NE(sent.error(), 0) << each.path;
        for (const auto* reply : {&prepared, &sent}) {
            EXPECT_NE(std::string(reply->message()).find(each.said), std::string::npos)
                << each.path << ": " << reply->message();
        }
    }
}

// The name that is sent makes something else of it: a constructor, what Python runs, a word that
// nothing can be called by. It has no `keep` that says so, and the program was broken in silence.
TEST_F(LspFixedName, ANewNameThatSaysMoreIsRefused) {
    struct Sent {
        Pointed at;
        std::string now;
    };

    const std::string word = "is a word of the language itself";
    const std::vector<Sent> all{
        {{"till/d.go", "go", "package till\n\nfunc load(by int) int { return by }\n", 2, 5, word},
         "type"},
        {{"till/d.go", "go", "package till\n\nfunc load(by int) int { return by }\n", 2, 10, word},
         "type"},
        {{"till/d.js", "javascript", "export class Desk {\n  load() { return 1; }\n}\n", 1, 3,
          "is the language's name for the constructor of Desk"},
         "constructor"},
        {{"till/d.py", "python", "class Desk:\n    def count(self):\n        return 1\n", 1, 9,
          "is run by code that does not write its name"},
         "__len__"},
        {{"till/d.java", "java", "class Desk {\n  public String label() { return \"\"; }\n}\n", 1,
          17, "is what `Object` calls a method"},
         "toString"},
    };
    std::vector<Pointed> files;
    for (const auto& each : all) {
        if (files.empty() || files.back().path != each.at.path) {
            files.push_back(each.at);
        }
    }
    index(files);
    for (const auto& [at, now] : all) {
        EXPECT_EQ(ask("prepareRename", at).error(), 0) << at.path;
        EXPECT_EQ(ask("rename", at, R"(,"newName":"zork")").error(), 0) << at.path;
        const auto sent = ask("rename", at, R"(,"newName":")" + now + '"');
        EXPECT_NE(sent.error(), 0) << at.path;
        EXPECT_NE(std::string(sent.message()).find("`" + now + "` " + at.said), std::string::npos)
            << at.path << ": " << sent.message();
    }
}

// Of a file that was never saved no index says it: its own text does.
TEST_F(LspFixedName, AFileThatWasNeverSavedIsAskedToo) {
    settle_index();
    const std::string fixed = "is a name of the language";
    for (const Pointed& each : std::vector<Pointed>{
             {"late/a.go", "go", "package late\n\nfunc init() {}\n", 2, 6, fixed},
             {"late/b.go", "go",
              "package late\n\ntype Till int\n\nfunc (t Till) String() string { return \"\" }\n", 4,
              15, fixed},
             {"late/C.java", "java", "class C {\n  public String toString() { return \"\"; }\n}\n",
              1, 17, fixed},
             {"late/C.cs", "csharp",
              "class C {\n  public override string ToString() { return \"\"; }\n}\n", 1, 26,
              "overrides a method of a base that is not indexed"},
         }) {
        open(uri(each.path), each.text, each.language);
        const auto sent = ask("rename", each, R"(,"newName":"zork")");
        EXPECT_NE(sent.error(), 0) << each.path;
        EXPECT_NE(sent.message().find(each.said), std::string::npos)
            << each.path << ": " << sent.message();
    }
    for (const auto& [at, now] : std::vector<std::pair<Pointed, std::string>>{
             {{"late/d.py", "python", "class Desk:\n    def count(self):\n        return 1\n", 1, 9,
               "is run by code that does not write its name"},
              "__len__"},
             {{"late/d.js", "javascript", "export class Desk {\n  load() { return 1; }\n}\n", 1, 3,
               "is the language's name for the constructor of Desk"},
              "constructor"},
             {{"late/D.java", "java", "class D {\n  public String label() { return \"\"; }\n}\n", 1,
               17, "is what `Object` calls a method"},
              "toString"},
         }) {
        open(uri(at.path), at.text, at.language);
        const auto free = ask("rename", at, R"(,"newName":"zork")");
        EXPECT_EQ(free.error(), 0) << at.path << ": " << free.message();
        const auto sent = ask("rename", at, R"(,"newName":")" + now + '"');
        EXPECT_NE(sent.error(), 0) << at.path;
        EXPECT_NE(sent.message().find("`" + now + "` " + at.said), std::string::npos)
            << at.path << ": " << sent.message();
    }
}

// `void later() {}` twice in a class was the answer. Of a file that is saved and of one that is
// not.
TEST_F(LspFixedName, ANewNameThatIsAnothersThereIsRefused) {
    struct Case {
        Pointed at; // `old`, which is to be `later`
        bool refused = true;
    };

    const std::vector<Case> all{
        {{"cs", "csharp", "class $ {\n  void old() {}\n  void later() {}\n}\n", 1, 7, ":3"}},
        {{"py", "python", "class $:\n    def old(self): pass\n    def later(self): pass\n", 1, 8,
          ":3"}},
        {{"ts", "typescript", "export function old() {}\nexport function later() {}\n", 0, 16,
          ":2"}},
        {{"rs", "rust", "pub fn old() {}\npub fn later() {}\n", 0, 7, ":2"}},
        {{"java", "java", "class $ {\n  void old(int a) {}\n  void later(int b) {}\n}\n", 1, 7,
          ":3"}},
        // An overload, and a field beside a method.
        {{"java", "java", "class $ {\n  void old(int a) {}\n  void later(String b) {}\n}\n", 1, 7,
          ""},
         false},
        {{"java", "java", "class $ {\n  int old;\n  void later() {}\n}\n", 1, 6, ""}, false},
    };
    for (const bool saved : {true, false}) {
        for (std::size_t i = 0; i < all.size(); ++i) {
            auto at = all[i].at;
            if (const auto name = at.text.find('$'); name != std::string::npos) {
                at.text.replace(name, 1, (saved ? "Held" : "Typed") + std::to_string(i));
            }
            at.path = (saved ? "held/one" : "typed/one") + std::to_string(i) + "." + at.path;
            if (saved) {
                spit(repo() / at.path, at.text);
                settle_index();
            }
            open(uri(at.path), at.text, at.language);
            const auto sent = ask("rename", at, R"(,"newName":"later")");
            EXPECT_EQ(sent.error() != 0, all[i].refused) << at.path << ": " << sent.message();
            if (all[i].refused) {
                const auto said =
                    "`later` is something else there already (" + uri(at.path) + at.said;
                EXPECT_NE(sent.message().find(said), std::string::npos)
                    << at.path << ": " << sent.message();
            }
        }
    }
}

// Go tells by the first letter who sees a name.
TEST_F(LspFixedName, ANewNameThatAnotherPackageDoesNotSeeIsRefused) {
    const Pointed at{"shop/shop.go", "go", "package shop\n\nfunc Open() int { return 1 }\n", 2, 5,
                     "(main.go:5)"};
    spit(repo() / "go.mod", "module m\n");
    spit(repo() / "main.go", "package main\n\nimport \"m/shop\"\n\n"
                             "func run() int { return shop.Open() }\n");
    index({at});
    const auto sent = ask("rename", at, R"(,"newName":"open")");
    EXPECT_NE(sent.error(), 0);
    EXPECT_NE(std::string(sent.message()).find(at.said), std::string::npos) << sent.message();
    EXPECT_EQ(ask("rename", at, R"(,"newName":"Shut")").error(), 0);
}

TEST_F(LspFixedName, WhatIsMerelyCalledSoIsRenamed) {
    const std::vector<Pointed> all{
        {"till/b.py", "python", "class Desk:\n    def init(self):\n        return 1\n", 1, 9, ""},
        {"till/b.rb", "ruby", "class Desk\n  def main\n  end\nend\n", 1, 7, ""},
        {"till/b.go", "go", "package till\n\ntype Desk int\n\nfunc (d Desk) init() {}\n", 4, 15,
         ""},
    };
    index(all);
    for (const auto& each : all) {
        EXPECT_EQ(ask("prepareRename", each).error(), 0) << each.path;
        const auto sent = ask("rename", each, R"(,"newName":"zork")");
        EXPECT_EQ(sent.error(), 0) << each.path << ": " << sent.message();
        EXPECT_NE(dump(sent).find("zork"), std::string::npos) << each.path;
    }
}

TEST_F(LspFixedName, WhatALibraryCallsIsRefusedWithItsContract) {
    const std::vector<Pointed> all{
        {"till/c.go", "go",
         "package till\n\ntype Till int\n\nfunc (t Till) String() string { return \"\" }\n", 4, 15,
         "`fmt.Stringer`"},
        {"till/C.java", "java", "class C {\n  public String toString() { return \"\"; }\n}\n", 1,
         17, "`Object`"},
    };
    index(all);
    for (const auto& each : all) {
        const auto sent = ask("rename", each, R"(,"newName":"zork")");
        EXPECT_NE(sent.error(), 0) << each.path;
        EXPECT_NE(std::string(sent.message()).find(each.said), std::string::npos)
            << each.path << ": " << sent.message();
    }
}

} // namespace
} // namespace ulsp::test
