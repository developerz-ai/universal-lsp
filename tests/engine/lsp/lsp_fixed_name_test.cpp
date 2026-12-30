// An editor offers no rename of a name that the language gives its meaning, neither when it asks
// whether there is one nor when it sends it.
#include "lsp_navigation_fixture.hpp"

#include <string>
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
