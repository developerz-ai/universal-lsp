// A rename writes the place that it is asked at, and what an editor is told can be renamed can be.
#include "lsp_unsaved_fixture.hpp"

#include <map>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

struct Spot {
    std::string path;
    std::string what; // the name begins `skip` bytes into it
    std::uint32_t skip = 0;
};

class LspRenamePlace : public LspBuffers {
protected:
    void SetUp() override {} // each test shows files of its own

    Reply prepared(const Spot& at_it) {
        const auto [path, line, character] = spot(at_it.path, at_it.what);
        return request("textDocument/prepareRename", at(uri(path), line, character + at_it.skip));
    }

    std::optional<std::vector<Loc>> renamed_at(const Spot& at_it) {
        const auto [path, line, character] = spot(at_it.path, at_it.what);
        return renamed(path, line, character + at_it.skip, "zork");
    }
};

// Each of them renamed the function around it, or the one that is called so, and stayed as it was.
TEST_F(LspRenamePlace, AWordThatStaysAsItIsRenamesNothing) {
    show({{"a.ts", "/** Will load it. */\nexport function load() {\n  return \"to load it\";\n}\n"
                   "export const word = 'load';\nexport const key = () => ({ load: 1 });\n"},
          {"b.py", "def stow():\n    \"\"\"To stow it.\"\"\"\n    return 1\n\n\nword = 'stow'\n"},
          {"c.go", "package c\n\n// trim says so\nfunc trim() string { return \"trim\" }\n"}});
    const std::vector<Spot> none{{"a.ts", "Will load", 5}, {"a.ts", "to load", 3},
                                 {"a.ts", "'load'", 1},    {"a.ts", "{ load: 1", 2},
                                 {"b.py", "To stow", 3},   {"b.py", "'stow'", 1},
                                 {"c.go", "trim says"},    {"c.go", "\"trim\"", 1}};
    for (const auto& each : none) {
        EXPECT_EQ(renamed_at(each), std::nullopt) << each.path << ": " << each.what;
    }
    for (const auto& each : {none[0], none[1], none[4], none[6]}) { // more than the name
        EXPECT_NE(prepared(each).error(), 0) << each.path << ": " << each.what;
    }
    for (const Spot& each : {Spot{"a.ts", "load()"}, {"b.py", "stow()"}, {"c.go", "trim()"}}) {
        EXPECT_EQ(prepared(each).error(), 0) << each.path;
        EXPECT_EQ(renamed_at(each), (std::vector<Loc>{spot(each.path, each.what)}));
    }
}

// In the braces of a string stands code.
TEST_F(LspRenamePlace, WhatAStringReadsIsRenamedFromThere) {
    show({{"a.ts", "export function load() {\n  return 1;\n}\n"
                   "export const word = `to load ${load()}`;\n"},
          {"b.py", "def stow():\n    return 1\n\n\nword = f\"to stow {stow()}\"\n"}});
    EXPECT_EQ(renamed_at({"a.ts", "{load()", 1}),
              (std::vector<Loc>{spot("a.ts", "load"), spot("a.ts", "load()}")}));
    EXPECT_EQ(renamed_at({"b.py", "{stow()", 1}),
              (std::vector<Loc>{spot("b.py", "stow"), spot("b.py", "stow()}")}));
    EXPECT_NE(prepared({"a.ts", "to load", 3}).error(), 0);
    EXPECT_NE(prepared({"b.py", "to stow", 3}).error(), 0);
}

// An editor opened its box for the new name, and no name went through.
TEST_F(LspRenamePlace, WhatNoNewNamePassesIsNotOffered) {
    show({{"q/Two.java", "package q;\nclass Two {\n  @Override public String toString() {\n"
                         "    return \"\";\n  }\n  int veer() {\n    return 1;\n  }\n}\n"},
          {"Cargo.toml", "[package]\nname = \"q\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", "mod two;\npub fn go() -> i32 {\n    two::veer()\n}\n"},
          {"src/two.rs", "pub fn veer() -> i32 {\n    1\n}\n"}});
    for (const Spot& each : {Spot{"q/Two.java", "toString"}, {"src/lib.rs", "mod two", 4}}) {
        EXPECT_NE(prepared(each).error(), 0) << each.path;
        EXPECT_EQ(renamed_at(each), std::nullopt) << each.path;
    }
    for (const Spot& each : {Spot{"q/Two.java", "veer"}, {"src/two.rs", "veer"}}) {
        EXPECT_EQ(prepared(each).error(), 0) << each.path;
        EXPECT_NE(renamed_at(each), std::nullopt) << each.path;
    }
}

// An editor shows the edits and nothing beside them: `getattr(till, 'load')` broke without a word.
TEST_F(LspRenamePlace, WhatStaysIsSaid) {
    show({{"a.py", "class Till:\n    def load(self):\n        return 1\n\n    def stow(self):\n"
                   "        return 2\n\n\ndef go(till):\n    return getattr(till, 'load')()\n"}});
    const auto message = [](const rpc::JsonValue& m) {
        const auto method = m.field("method");
        return method.present() && method.as_string() == "window/showMessage";
    };
    EXPECT_NE(renamed_at({"a.py", "stow"}), std::nullopt);
    EXPECT_FALSE(log_.has(message)) << "nothing stays";
    EXPECT_EQ(renamed_at({"a.py", "load"}), (std::vector<Loc>{spot("a.py", "load")}));
    EXPECT_NE(log_.wait(message, "what stays").find("in strings that spell it (a.py:10)"),
              std::string::npos);
}

} // namespace
} // namespace ulsp::test
