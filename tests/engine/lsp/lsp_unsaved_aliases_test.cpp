// What an open text takes from a module by another name than its own, and from another module than
// the saved text did. A default has the name that its importer gives it, and a module in between
// may hand on `Quay` as `Q`: then no text beside that one writes the name that is asked about.
#include "lsp_unsaved_fixture.hpp"

#include <algorithm>
#include <string>

namespace ulsp::test {
namespace {

class LspUnsavedAliases : public LspBuffers {
protected:
    void SetUp() override {
        show({{"bay/base.ts", "export default class Base { ride() { return 1; } }\n"},
              {"bay/other.ts", "export class Other {}\n"},
              {"bay/quay.ts", "export class Quay { veer() { return 1; } }\n"
                              "export function tie() { return 1; }\n"
                              "export default function moor() { return 2; }\n"},
              {"bay/pier.ts", "export class Quay { veer() { return 3; } }\n"
                              "export function tie() { return 3; }\n"},
              {"bay/bridge.ts", "export { Quay, tie as bind } from './quay';\n"},
              {"bay/relay.ts", "export { Quay as Q } from './bridge';\n"},
              {"bay/saved.ts", "import Parent from './base';\nimport { Q } from './relay';\n"
                               "import { Other } from './other';\n"
                               "export class Child extends Parent {}\n"
                               "export class Two extends Q {}\n"
                               "export const other = Other;\n"},
              {"bay/shop.ts", "import * as shop from './quay';\n"
                              "export class Mine extends shop.Quay {}\n"},
              {"cove/a.py", "class Quay:\n    def veer(self):\n        return 1\n\n\n"
                            "def tie():\n    return 1\n"},
              {"cove/b.py", "class Quay:\n    def veer(self):\n        return 2\n"},
              {"cove/bridge.py", "from cove.a import Quay, tie as bind\n"},
              {"cove/relay.py", "from cove.bridge import Quay as Q\n"},
              {"cove/use.py", "from cove.relay import Q\n\n\n"
                              "def go(q: Q):\n    return q.veer()\n"},
              {"cove/two.py", "class Quay:\n    def list(self):\n        return 1\n\n\n"
                              "class Pier:\n    def list(self):\n        return 2\n"},
              {"cove/turn.py", "from cove.two import Quay as Old, Pier as New\n"},
              {"cove/turned.py", "from cove.turn import Old\n\n\n"
                                 "def go(old: Old):\n    return old.list()\n"},
              {"cove/loose.py", "def pull(rope):\n    return rope.heave()\n"}});
        // They stay as they are on the disk, and no editor shows them.
        for (const std::string path :
             {"bay/relay.ts", "bay/saved.ts", "cove/relay.py", "cove/use.py", "cove/turned.py"}) {
            notify("textDocument/didClose", R"({"textDocument":{"uri":")" + uri(path) + R"("}})");
        }
    }

    Places callers(const Loc& from) {
        const auto& [path, line, character] = from;
        return hierarchy_ends("incomingCalls", path, line, character);
    }

    Places jump(const Loc& from) {
        const auto& [path, line, character] = from;
        return definition(path, line, character);
    }

    /// `which`: "supertypes" of what is there, or "subtypes".
    Places types(const std::string& which, const Loc& from) {
        const auto& [path, line, character] = from;
        const Reply prepared =
            request("textDocument/prepareTypeHierarchy", at(uri(path), line, character));
        rpc::MutDoc d;
        const std::string item = d.write(d.copy(prepared.result().elements().at(0)));
        const Reply r = request("typeHierarchy/" + which, R"({"item":)" + item + "}");
        Places out;
        for (const auto& end : r.result().elements()) {
            out.push_back(loc(end.require("uri"), end.require("selectionRange")));
        }
        std::ranges::sort(out);
        return out;
    }

    void show_again(const std::string& path) { open(uri(path), files_.at(path)); }
};

TEST_F(LspUnsavedAliases, ATypeIsBuiltOnABaseThatItsTextGivesAnotherName) {
    create("bay/new.ts", "import Up from './base';\nimport { Q } from './relay';\n"
                         "class Late extends Up {}\nclass Later extends Q {}\n");
    EXPECT_EQ(types("subtypes", spot("bay/base.ts", "Base")),
              (Places{spot("bay/new.ts", "Late"), spot("bay/saved.ts", "Child")}));
    EXPECT_EQ(types("subtypes", spot("bay/quay.ts", "Quay")),
              (Places{spot("bay/new.ts", "Later"), spot("bay/saved.ts", "Two"),
                      spot("bay/shop.ts", "Mine")}));
}

TEST_F(LspUnsavedAliases, ABaseThatWasTakenAwayByAnotherNameIsNone) {
    show_again("bay/saved.ts");
    edit("bay/saved.ts", "extends Parent", "extends Other");
    edit("bay/saved.ts", "extends Q ", "");
    EXPECT_EQ(types("subtypes", spot("bay/base.ts", "Base")), Places{});
    EXPECT_EQ(types("subtypes", spot("bay/other.ts", "Other")),
              Places{spot("bay/saved.ts", "Child")});
    EXPECT_EQ(types("subtypes", spot("bay/quay.ts", "Quay")), Places{spot("bay/shop.ts", "Mine")});
}

TEST_F(LspUnsavedAliases, AFunctionIsCalledByWhateverNameAnImportGivesIt) {
    create("bay/new.ts", "import drop, { tie } from './quay';\nimport { bind } from './bridge';\n"
                         "function one() { drop(); }\nfunction two() { bind(); }\n");
    EXPECT_EQ(callers(spot("bay/quay.ts", "moor")), Places{spot("bay/new.ts", "one")});
    EXPECT_EQ(callers(spot("bay/quay.ts", "tie")), Places{spot("bay/new.ts", "two")});
    create("cove/new.py", "from cove.bridge import bind\n\n\ndef one():\n    return bind()\n");
    EXPECT_EQ(callers(spot("cove/a.py", "tie")), Places{spot("cove/new.py", "one")});
}

// No index has heard of any of the three.
TEST_F(LspUnsavedAliases, AFunctionThatIsTypedIsCalledThroughAModuleInBetween) {
    create("bay/fresh.ts", "export function fresh() { return 1; }\n");
    create("bay/first.ts", "export { fresh as first } from './fresh';\n");
    create("bay/new.ts", "import { first } from './first';\nfunction go() { first(); }\n");
    EXPECT_EQ(callers(spot("bay/fresh.ts", "fresh")), Places{spot("bay/new.ts", "go")});
}

// A saved file knows the class as `Q` alone, through a module that nobody touched: what the one
// before that takes by now is another class, and a rename of the first is none of its members.
TEST_F(LspUnsavedAliases, ASavedFileFollowsAnotherNameThroughATextThatIsNotSaved) {
    edit("cove/bridge.py", "cove.a import Quay, tie as bind", "cove.b import Quay");
    EXPECT_EQ(references(spot("cove/b.py", "veer")),
              (Places{spot("cove/b.py", "veer"), spot("cove/use.py", "veer")}));
    const auto written = renamed(spot("cove/a.py", "veer"));
    EXPECT_TRUE(!written || *written == Places{spot("cove/a.py", "veer")});

    edit("bay/bridge.ts", "'./quay'", "'./pier'");
    EXPECT_EQ(types("subtypes", spot("bay/pier.ts", "Quay")), Places{spot("bay/saved.ts", "Two")});
    EXPECT_EQ(types("subtypes", spot("bay/quay.ts", "Quay")), Places{spot("bay/shop.ts", "Mine")});
}

// The same from below: what the file extends it does not say itself.
TEST_F(LspUnsavedAliases, ASavedTypeIsBuiltOnWhatATextThatIsNotSavedHandsOn) {
    show_again("bay/saved.ts");
    const auto two = spot("bay/saved.ts", "Two");
    EXPECT_EQ(types("supertypes", two), Places{spot("bay/quay.ts", "Quay")});
    edit("bay/bridge.ts", "'./quay'", "'./pier'");
    EXPECT_EQ(types("supertypes", two), Places{spot("bay/pier.ts", "Quay")});
    EXPECT_EQ(types("supertypes", spot("bay/saved.ts", "Child")),
              Places{spot("bay/base.ts", "Base")});
}

// Both are taken from where they were, each by the name that the other had.
TEST_F(LspUnsavedAliases, ASavedFileFollowsTwoNamesThatChangedPlaces) {
    edit("cove/turn.py", "Quay as Old, Pier as New", "Quay as New, Pier as Old");
    const auto quay = spot("cove/two.py", "list");
    const auto pier = spot("cove/two.py", "list", 1);
    const auto use = spot("cove/turned.py", "list");
    EXPECT_EQ(references(pier), (Places{use, pier}));
    const auto written = renamed(quay);
    EXPECT_TRUE(!written || *written == Places{quay});
}

// Python asks which of the statements of a name is the last, and the text has none of the old one.
TEST_F(LspUnsavedAliases, AFunctionThatWasGivenAnotherNameByHandHasItsUses) {
    edit("cove/a.py", "def tie", "def knot");
    const auto knot = spot("cove/a.py", "knot");
    const auto found = references(knot);
    EXPECT_EQ(std::ranges::count(found, knot), 1);
}

// `./other` has no `Quay`: that the saved text had one of that name from elsewhere says nothing.
TEST_F(LspUnsavedAliases, AModuleThatIsAnotherByNowHasNotWhatTheOldOneHad) {
    EXPECT_EQ(types("supertypes", spot("bay/shop.ts", "Mine")),
              Places{spot("bay/quay.ts", "Quay")});
    edit("bay/shop.ts", "'./quay'", "'./other'");
    EXPECT_EQ(types("supertypes", spot("bay/shop.ts", "Mine")), Places{});
    edit("bay/shop.ts", "'./other'", "'./pier'");
    EXPECT_EQ(types("supertypes", spot("bay/shop.ts", "Mine")),
              Places{spot("bay/pier.ts", "Quay")});
}

TEST_F(LspUnsavedAliases, AModuleThatOnlyAnEditorHasIsWhereItsNameLeads) {
    create("bay/fresh.ts", "export function fresh() { return 1; }\n");
    create("bay/new.ts", "import * as all from './fresh';\nall.fresh();\n");
    const Places script{Loc{"bay/fresh.ts", 0, 0}};
    EXPECT_EQ(jump(spot("bay/new.ts", "/fresh")), script);
    EXPECT_EQ(jump(spot("bay/new.ts", "all")), script);
    create("cove/fresh.py", "def fresh():\n    return 1\n");
    create("cove/new.py", "import cove.fresh\nfrom cove import fresh as all\nall.fresh()\n");
    const Places python{Loc{"cove/fresh.py", 0, 0}};
    EXPECT_EQ(jump(spot("cove/new.py", "fresh")), python);
    EXPECT_EQ(jump(spot("cove/new.py", "all.")), python);
}

// Text alone, as the indexer has a file with a NUL in it: the class was in the text before.
TEST_F(LspUnsavedAliases, ATextThatIsNoSourceAnyMoreHasNothing) {
    create("cove/new.py", "from cove.a import Quay as Mine\n\n\ndef go():\n    return Mine()\n");
    EXPECT_EQ(jump(spot("cove/new.py", "Mine", 1)), Places{spot("cove/a.py", "Quay")});
    create("cove/a.py", std::string(3, '\0') + "\n\n\n\n");
    EXPECT_EQ(jump(spot("cove/new.py", "Mine", 1)), Places{});
}

TEST_F(LspUnsavedAliases, ATextThatIsNoSourceAnyMoreMayUseNothing) {
    create("cove/late.py", "class Winch:\n    def heave(self):\n        return 1\n");
    const auto heave = spot("cove/late.py", "heave");
    EXPECT_EQ(renamed(heave), std::nullopt) << "`rope` may be one";
    create("cove/loose.py", std::string(3, '\0') + "\n\n\n\n");
    EXPECT_EQ(renamed(heave), Places{heave}) << refusal(heave);
}

/// Kotlin reads `till.level`, and Java's `getLevel()` runs: only an edge says that this is a call.
class LspUnsavedAccessors : public LspBuffers {
protected:
    void SetUp() override {
        show({{"quay/Till.java",
               "package quay;\npublic class Till {\n  public int getLevel() { return 1; }\n}\n"},
              {"quay/Desk.java",
               "package quay;\npublic class Desk {\n  public int getLevel() { return 2; }\n}\n"},
              {"quay/Use.kt", "package quay\n\nfun go(till: Till, desk: Desk): Int {\n"
                              "    return till.level\n}\n"}});
    }

    void called(const Places& callees) {
        const auto [path, line, character] = spot("quay/Use.kt", "go");
        EXPECT_EQ(hierarchy_ends("outgoingCalls", path, line, character), callees);
        for (const std::string file : {"quay/Till.java", "quay/Desk.java"}) {
            const auto level = spot(file, "getLevel");
            const auto& [java, row, column] = level;
            const bool runs = std::ranges::find(callees, level) != callees.end();
            EXPECT_EQ(hierarchy_ends("incomingCalls", java, row, column),
                      runs ? Places{spot("quay/Use.kt", "go")} : Places{})
                << file;
        }
    }
};

TEST_F(LspUnsavedAccessors, APropertyOfAnotherValueRunsTheAccessorOfTheFirstNoMore) {
    const Places till{spot("quay/Till.java", "getLevel")};
    called(till);
    edit("quay/Use.kt", "fun go", "// said\nfun go");
    called(till);
    edit("quay/Use.kt", "till.level", "desk.level");
    called({});
}

/// `~q(bar)` is a call of `sigil_q`, and `port.level = 1` one of `level=`: the code says neither.
class LspSpelledOtherwise : public LspBuffers {
protected:
    void SetUp() override {
        show({{"lib/quay.ex", "defmodule Quay do\n  def sigil_q(term, _), do: term\nend\n"},
              {"lib/user.ex", user("User")},
              {"lib/port.rb", "class Port\n  def level=(to)\n    @to = to\n  end\nend\n"},
              {"lib/dock.rb", dock("moor")}});
    }

    static std::string user(const std::string& name) {
        return "defmodule " + name + " do\n  import Quay\n  def one, do: ~q(bar)\nend\n";
    }

    static std::string dock(const std::string& name) {
        return "require_relative 'port'\n\ndef " + name +
               "\n  port = Port.new\n  port.level = 1\nend\n";
    }

    Places callers(const Loc& from) {
        const auto& [path, line, character] = from;
        return hierarchy_ends("incomingCalls", path, line, character);
    }

    /// `of`, one place to the right: what stands behind the `~` or the dot.
    Loc behind(const std::string& path, const std::string& of) const {
        auto at = spot(path, of);
        ++std::get<2>(at);
        return at;
    }
};

TEST_F(LspSpelledOtherwise, AUseIsOneInAnEditedTextToo) {
    for (const bool edited : {false, true}) {
        SCOPED_TRACE(edited);
        if (edited) {
            edit("lib/user.ex", "defmodule", "# said\ndefmodule");
            edit("lib/dock.rb", "require", "# said\nrequire");
        }
        const auto sigil = spot("lib/quay.ex", "sigil_q");
        EXPECT_EQ(references(sigil), (Places{sigil, behind("lib/user.ex", "~q")}));
        EXPECT_EQ(callers(sigil), Places{spot("lib/user.ex", "one")});
        const auto setter = spot("lib/port.rb", "level=");
        const auto use = behind("lib/dock.rb", ".level");
        EXPECT_EQ(references(setter), (Places{use, setter}));
        EXPECT_EQ(callers(setter), Places{spot("lib/dock.rb", "moor")});
        EXPECT_EQ(definition("lib/dock.rb", std::get<1>(use), std::get<2>(use)), Places{setter});
    }
}

TEST_F(LspSpelledOtherwise, AUseIsOneInATextThatWasNeverSaved) {
    create("lib/late.ex", user("Late"));
    create("lib/late.rb", dock("tow"));
    const auto sigil = spot("lib/quay.ex", "sigil_q");
    EXPECT_EQ(references(sigil),
              (Places{behind("lib/late.ex", "~q"), sigil, behind("lib/user.ex", "~q")}));
    // `import Quay` names nothing of what it brings, so that `~q` in a text that the index has not
    // is a guess, and a guess is no caller. So it is with `bar()` there.
    EXPECT_EQ(callers(sigil), Places{spot("lib/user.ex", "one")});
    const auto setter = spot("lib/port.rb", "level=");
    EXPECT_EQ(references(setter),
              (Places{behind("lib/dock.rb", ".level"), behind("lib/late.rb", ".level"), setter}));
    EXPECT_EQ(callers(setter), (Places{spot("lib/dock.rb", "moor"), spot("lib/late.rb", "tow")}));
}

} // namespace
} // namespace ulsp::test
