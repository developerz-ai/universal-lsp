// A rename while documents show what nobody saved. The index has not seen that text: whatever in it
// goes by the name is renamed with the rest, or the rename is refused and says where it stands.
#include "lsp_unsaved_fixture.hpp"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <tuple>

namespace ulsp::test {
namespace {

class LspUnsavedRename : public LspBuffers {
protected:
    void SetUp() override {
        show(
            {{"bay/base.ts", "export class Base {\n  stow(): number { return 1; }\n}\n"
                             "export function go(base: Base) { return base.stow(); }\n"},
             {"bay/sub.ts", "import { Base } from './base';\nexport class Sub extends Base {\n}\n"},
             {"bay/pick.ts", "export function pick(a: any): any {\n  return a;\n}\npick(1);\n"},
             {"bay/row.ts", "export interface Row { price: number }\n"
                            "export function sum(rows: Row[]): number {\n  let all = 0;\n"
                            "  for (const row of rows) all += row.price;\n  return all;\n}\n"},
             {"bay/two.ts", "export class Two {\n  veer() { return 1; }\n}\n"
                            "export class Three {\n  veer() { return 2; }\n}\n"},
             {"cove/item.py", "class Item:\n    def tie(self, other: \"Item\"):\n"
                              "        return Item()\n\n\ndef use(one: \"Item\") -> \"Item\":\n"
                              "    return one\n"},
             {"cove/more.py", "from cove.item import Item\n\n\nclass More(Item):\n    pass\n"},
             {"dock/models/crate.rb", "class Crate < ApplicationRecord\nend\n"},
             {"dock/models/shop.rb", "class Shop < ApplicationRecord\n"
                                     "  has_many :rows, class_name: \"Crate\"\nend\n"},
             {"hold/keel.hpp", "#pragma once\nstruct Keel {\n  int trim();\n  int list();\n};\n"},
             {"hold/keel.cpp", "#include \"keel.hpp\"\nint Keel::list() { return 1; }\n"},
             {"quay/Runner.java", "package quay;\ninterface Runner {\n  void haul(int a);\n}\n"},
             {"quay/Fine.java", "package quay;\nclass Fine implements Runner {\n}\n"}});
    }

    /// The whole name goes, from wherever it is asked.
    void goes_whole(const std::string& name, const Loc& from) {
        EXPECT_EQ(renamed(from), std::optional(all_of(name))) << refusal(from);
    }
};

TEST_F(LspUnsavedRename, AnOverrideThatWasTyped) {
    edit("bay/sub.ts", "{\n}", "{\n  stow(): number { return 2; }\n}");
    goes_whole("stow", spot("bay/base.ts", "stow"));
    goes_whole("stow", spot("bay/sub.ts", "stow"));
}

TEST_F(LspUnsavedRename, AnOverrideThatWasTypedInPython) {
    edit("cove/more.py", "    pass", "    def tie(self, other):\n        return self");
    goes_whole("tie", spot("cove/item.py", "tie"));
}

TEST_F(LspUnsavedRename, TheMethodOfAnInterfaceThatWasTyped) {
    edit("quay/Fine.java", "{\n}", "{\n  public void haul(int a) {}\n}");
    goes_whole("haul", spot("quay/Runner.java", "haul"));
}

// Java's `haul(String)` is another method.
TEST_F(LspUnsavedRename, NotAnOverloadThatWasTyped) {
    edit("quay/Fine.java", "{\n}", "{\n  public void haul(int a) {}\n  void haul(String b) {}\n}");
    auto places = all_of("haul");
    std::erase(places, spot("quay/Fine.java", "haul", 1));
    EXPECT_EQ(renamed(spot("quay/Runner.java", "haul")), std::optional(places));
}

// The one above takes the place that the other had, and not its name.
TEST_F(LspUnsavedRename, AnOverloadThatWasTypedAboveIt) {
    edit("quay/Runner.java", "  void haul(int a);", "  void haul(String b);\n  void haul(int a);");
    EXPECT_EQ(renamed(spot("quay/Runner.java", "haul", 1)),
              (Places{spot("quay/Runner.java", "haul", 1)}));
    EXPECT_EQ(renamed(spot("quay/Runner.java", "haul")),
              (Places{spot("quay/Runner.java", "haul")}));
}

TEST_F(LspUnsavedRename, TheBodyOfADeclaredMethod) {
    edit("hold/keel.cpp", "int Keel::list", "int Keel::trim() { return 2; }\nint Keel::list");
    goes_whole("trim", spot("hold/keel.hpp", "trim"));
    goes_whole("trim", spot("hold/keel.cpp", "trim"));
}

TEST_F(LspUnsavedRename, TheOverloadsOfAFunctionOfTypeScript) {
    edit("bay/pick.ts", "export function pick(a: any)",
         "export function pick(a: string): string;\nexport function pick(a: any)");
    goes_whole("pick", spot("bay/pick.ts", "pick"));
    goes_whole("pick", spot("bay/pick.ts", "pick", 1));
}

TEST_F(LspUnsavedRename, AMethodOfAClassThatWasGivenTheBase) {
    edit("bay/two.ts", "class Three", "class Three extends Two");
    goes_whole("veer", spot("bay/two.ts", "veer"));
}

TEST_F(LspUnsavedRename, AnOverrideInAFileThatWasNeverSaved) {
    create("bay/late.ts", "import { Base } from './base';\n"
                          "export class Late extends Base {\n  stow(): number { return 3; }\n}\n");
    goes_whole("stow", spot("bay/base.ts", "stow"));
}

TEST_F(LspUnsavedRename, AMethodThatOnlyTheEditorHas) {
    edit("bay/base.ts", "export class Base {", "export class Base {\n  heave() { return 7; }");
    edit("bay/base.ts", "return base.stow()", "return base.stow() + base.heave()");
    edit("bay/sub.ts", "{\n}", "{\n  twice() { return this.heave() + this.heave(); }\n}");
    goes_whole("heave", spot("bay/base.ts", "heave"));
    goes_whole("heave", spot("bay/sub.ts", "heave"));
}

// The language runs it by that name.
TEST_F(LspUnsavedRename, NotAConstructorThatWasTyped) {
    edit("bay/sub.ts", "{\n}", "{\n  constructor() { super(); }\n}");
    const std::string why = "is a name of the language";
    EXPECT_NE(refusal(spot("bay/sub.ts", "constructor")).find(why), std::string::npos);
    edit("cove/more.py", "    pass", "    def __init__(self):\n        self.one = 1");
    EXPECT_NE(refusal(spot("cove/more.py", "__init__")).find(why), std::string::npos);
}

TEST_F(LspUnsavedRename, AFunctionThatOnlyTheEditorHas) {
    edit("bay/base.ts", "export class Base",
         "export function heave() { return 7; }\n"
         "export class Base");
    edit("bay/sub.ts", "import { Base }", "import { Base, heave }");
    edit("bay/sub.ts", "{\n}", "{\n  twice() { return heave() + heave(); }\n}");
    goes_whole("heave", spot("bay/base.ts", "heave"));
}

// Its type was given another name by hand.
TEST_F(LspUnsavedRename, AMemberOfATypeThatWasRenamedByHand) {
    edit("bay/row.ts", "interface Row", "interface Line");
    edit("bay/row.ts", "rows: Row[]", "rows: Line[]");
    goes_whole("price", spot("bay/row.ts", "price"));
    goes_whole("price", spot("bay/row.ts", "price", 1));
}

// Nothing says that `cost` is what the use means.
TEST_F(LspUnsavedRename, NotTheUsesOfAMemberThatWasRenamedByHand) {
    edit("bay/row.ts", "{ price: number }", "{ cost: number }");
    EXPECT_EQ(renamed(spot("bay/row.ts", "price")), std::nullopt);
}

TEST_F(LspUnsavedRename, AStringOfPythonThatNamesTheClass) {
    edit("cove/item.py", "    return one\n",
         "    return one\n\n\ndef more(one: \"Item\"):\n    return one\n");
    goes_whole("Item", spot("cove/item.py", "Item"));
}

TEST_F(LspUnsavedRename, AStringOfRailsThatNamesTheClass) {
    edit("dock/models/shop.rb", "\"Crate\"\n",
         "\"Crate\"\n  has_many :others, class_name: \"Crate\"\n");
    goes_whole("Crate", spot("dock/models/crate.rb", "Crate"));
}

TEST_F(LspUnsavedRename, AFileThatWasNeverSaved) {
    create("bay/new.ts", "import { Base, go } from './base';\n"
                         "export function late(base: Base) { return go(base) + base.stow(); }\n");
    goes_whole("go", spot("bay/base.ts", "go"));
    goes_whole("stow", spot("bay/base.ts", "stow"));
    goes_whole("stow", spot("bay/new.ts", "stow"));
    EXPECT_EQ(references(spot("bay/base.ts", "stow")), all_of("stow"));
}

TEST_F(LspUnsavedRename, AFileThatWasDeletedWhileItIsOpen) {
    edit("bay/sub.ts", "{\n}", "{\n  both() { return this.stow(); }\n}");
    std::filesystem::remove(repo() / "bay/sub.ts");
    settle_index();
    goes_whole("stow", spot("bay/base.ts", "stow"));
}

// What the import above it proves, whatever function it was typed in.
TEST_F(LspUnsavedRename, AUseInAFunctionThatWasTyped) {
    edit("bay/sub.ts", "import { Base }", "import { Base, go }");
    edit("bay/sub.ts", "{\n}\n",
         "{\n}\nexport const more = go(new Base());\n"
         "export function two() { return go(new Base()); }\n");
    goes_whole("go", spot("bay/base.ts", "go"));
    edit("cove/more.py", "    pass\n", "    pass\n\n\ndef two():\n    return Item()\n");
    goes_whole("Item", spot("cove/item.py", "Item"));
}

// A receiver of no known type: it may be one.
TEST_F(LspUnsavedRename, IsRefusedForWhatNobodyCanTell) {
    create("bay/new.ts", "export function late(any: any) { return any.stow(); }\n");
    const auto why = refusal(spot("bay/base.ts", "stow"));
    EXPECT_NE(why.find("bay/new.ts:1"), std::string::npos) << why;
}

// `this.stow()` where a library has the base.
TEST_F(LspUnsavedRename, IsRefusedForAMemberThatABaseMayHaveWhichNobodyKnows) {
    create("bay/new.ts", "import { Far } from 'far';\nclass Late extends Far {\n"
                         "  run() { return this.stow(); }\n}\n");
    const auto why = refusal(spot("bay/base.ts", "stow"));
    EXPECT_NE(why.find("bay/new.ts:3"), std::string::npos) << why;
}

// `self` is a word of Python, Ruby and Rust, and a name like any other here.
TEST_F(LspUnsavedRename, OfAParameterThatIsCalledAsAnotherLanguageCallsTheObject) {
    create("bay/new.ts", "import { Two } from './two';\nclass Quay {\n  veer() { return 0; }\n"
                         "  turn(self: Two) { return self.veer(); }\n}\n");
    EXPECT_EQ(renamed(spot("bay/two.ts", "veer")),
              (Places{spot("bay/new.ts", "veer", 1), spot("bay/two.ts", "veer")}));
}

// Of another class, and of a function around it.
TEST_F(LspUnsavedRename, LeavesWhatIsAnothersInAFileThatWasNeverSaved) {
    create("bay/new.ts", "class Other { stow() { return 1; } }\n"
                         "export function late(other: Other) { return other.stow(); }\n"
                         "export function own() { const stow = 1; return stow; }\n"
                         "// stow\nexport const said = 'stow away';\n");
    auto places = all_of("stow");
    std::erase_if(places, [](const Loc& at) { return std::get<0>(at) == "bay/new.ts"; });
    EXPECT_EQ(renamed(spot("bay/base.ts", "stow")), std::optional(places));
}

// Two modules have the name, and the file takes the one and then the other.
class LspBoundTwice : public LspBuffers {
protected:
    void SetUp() override {
        show({{"cove/item.py", "class Item:\n    pass\n"},
              {"cove/slow.py", "class Item:\n    pass\n"},
              {"cove/use.py", "from cove.item import Item\n\nItem()\n\n"
                              "from cove.slow import Item\n\n\ndef use(one):\n    return one\n"}});
    }
};

TEST_F(LspBoundTwice, AStringIsNotOfTheClassThatTheFirstImportBrings) {
    edit("cove/use.py", "def use(one)", "def use(one: \"Item\")");
    refused_for(spot("cove/item.py", "Item"), "cove/use.py:8");
}

/// A file that nobody opened writes the name of a method of one class, and of what nobody knows.
class LspBesideAProvenOne : public LspBuffers {
protected:
    void SetUp() override {
        show({{"bay/known.ts", "export class Known { open() { return 1; } }\n"},
              {"bay/gate.ts", "export class Gate {\n}\n"},
              {"bay/use.ts", "import { Known } from './known';\n"
                             "export function go(known: Known, pending: any) {\n"
                             "  known.open();\n  pending.open();\n}\n"}});
    }
};

// What the function is proven to call says nothing of the other call in it.
TEST_F(LspBesideAProvenOne, TheOtherStopsTheRenameOfAMethodThatWasTyped) {
    edit("bay/gate.ts", "{\n}", "{\n  open() { return 2; }\n}");
    refused_for(spot("bay/gate.ts", "open"), "bay/use.ts:4");
}

/// The same beside a file that nobody has open.
class LspWrittenSince : public LspBuffers {
protected:
    void SetUp() override {
        spit(repo() / "bay/use.ts", kUse);
        spit(repo() / "bay/late.ts", "export function late(pending: any) {\n}\n");
        spit(repo() / "bay/known.ts", kKnown + "}\n");
        show({{"bay/gate.ts", "export class Gate {\n}\n"}});
    }

    const std::string kUse = "export function go(pending: any) {\n  pending.open();\n}\n";
    const std::string kKnown = "export class Known { open() { return 1; } }\n"
                               "export function known(it: Known, pending: any) {\n  it.open();\n";
};

// The index has not read it again yet.
TEST_F(LspWrittenSince, APlaceIsWhereTheFileHasItByNow) {
    edit("bay/gate.ts", "{\n}", "{\n  open() { return 2; }\n}");
    refused_for(spot("bay/gate.ts", "open"), "bay/use.ts:2");
    spit(repo() / "bay/use.ts", "// " + std::string(60, '-') + "\n" + kUse);
    refused_for(spot("bay/gate.ts", "open"), "bay/use.ts:3");
}

// What the index has of either file says that nothing in it may mean the method: one has no such
// word, the other has it for another's alone.
TEST_F(LspWrittenSince, AFileMayWriteTheNameThatItHadNotOrHadForAnother) {
    spit(repo() / "bay/use.ts", "export const go = 1;\n");
    edit("bay/gate.ts", "{\n}", "{\n  open() { return 2; }\n}");
    const auto open = spot("bay/gate.ts", "open");
    EXPECT_EQ(renamed(open), Places{open}) << refusal(open);
    spit(repo() / "bay/late.ts", "export function late(pending: any) {\n  pending.open();\n}\n");
    refused_for(open, "bay/late.ts:2");
    spit(repo() / "bay/late.ts", "export function late(pending: any) {\n}\n");
    spit(repo() / "bay/known.ts", kKnown + "  pending.open();\n}\n");
    refused_for(open, "bay/known.ts:4");
}

/// A class in two files.
class LspPartialType : public LspBuffers {
protected:
    void SetUp() override {
        show({{"shop/Load.cs", "namespace Shop;\npublic partial class Till {\n"
                               "  public void Load() {}\n}\n"},
              {"shop/More.cs", "namespace Shop;\npublic partial class Till {\n}\n"},
              {"shop/Keep.cs", "namespace Shop;\npublic partial class Door {\n"
                               "  public void fresh() {}\n}\n"},
              {"shop/Door.cs", "namespace Shop;\npublic partial class Door {\n}\n"}});
    }

    void taken_for(const Loc& from, const std::string& place) {
        EXPECT_EQ(renamed(from), std::nullopt);
        const auto why = refusal(from);
        EXPECT_NE(why.find("is something else there already"), std::string::npos) << why;
        EXPECT_NE(why.find("/" + place), std::string::npos) << why;
    }
};

// Either of the two is typed: what would get the name, or what has it.
TEST_F(LspPartialType, ANameThatItsOtherPartHasIsTaken) {
    edit("shop/More.cs", "{\n}", "{\n  public void fresh() {}\n}");
    taken_for(spot("shop/Load.cs", "Load"), "shop/More.cs:3");
    edit("shop/Door.cs", "{\n}", "{\n  public void Late() {}\n}");
    taken_for(spot("shop/Door.cs", "Late"), "shop/Keep.cs:3");
}

/// A class, and one that is built on it: in another file, and below it.
class LspTypedBelow : public LspBuffers {
protected:
    void SetUp() override {
        show({{"cove/base.py", "class Base:\n    def load(self):\n        return 1\n\n\n"
                               "class Late(Base):\n    pass\n"},
              {"cove/child.py", "from cove.base import Base\n\n\nclass Child(Base):\n    pass\n"},
              {"cove/free.py", "from cove.base import Base\n\n\n"
                               "class Free:\n    def fresh(self):\n        return 2\n"},
              {"cove/other.py", "class Other:\n    pass\n"}});
    }

    void taken_for(const Loc& from, const std::string& place) {
        EXPECT_EQ(renamed(from), std::nullopt);
        const auto why = refusal(from);
        EXPECT_NE(why.find("is something else there already"), std::string::npos) << why;
        EXPECT_NE(why.find("/" + place), std::string::npos) << why;
    }

    const std::string kFresh = "    def fresh(self):\n        return 2\n";
};

// `Child().load()` would call the other one from then on.
TEST_F(LspTypedBelow, ANameThatATypeBuiltOnItHasIsTaken) {
    const auto load = spot("cove/base.py", "load");
    edit("cove/other.py", "    pass\n", kFresh);
    EXPECT_EQ(renamed(load), Places{load}) << refusal(load);
    edit("cove/child.py", "    pass\n", kFresh);
    taken_for(load, "cove/child.py:5");
    edit("cove/child.py", kFresh, "    pass\n");
    edit("cove/base.py", "    pass\n", kFresh);
    taken_for(load, "cove/base.py:7");
    edit("cove/base.py", kFresh, "    pass\n");
    edit("cove/free.py", "class Free", "class Free(Base)");
    taken_for(load, "cove/free.py:5");
}

// The one that is typed is renamed, to what the base has.
TEST_F(LspTypedBelow, ANameThatItsBaseHasIsTaken) {
    edit("cove/child.py", "    pass\n", "    def late(self):\n        return 2\n");
    edit("cove/base.py", "def load", "def fresh");
    taken_for(spot("cove/child.py", "late"), "cove/base.py:2");
}

/// So many classes with a method `shut` that no edge guesses which of them a call means.
class LspPresumedToBeAnothers : public LspBuffers {
protected:
    void SetUp() override {
        std::string till = "class Till:\n    def shut(self):\n        return 1\n";
        for (int i = 0; i < 40; ++i) {
            till +=
                "\n\nclass Box" + std::to_string(i) + ":\n    def shut(self):\n        return 2\n";
        }
        show({{"cove/till.py", till},
              {"cove/door.py", "from cove.till import Till\n\n\nclass Named:\n    pass\n\n\n"
                               "def one(n: Named):\n    n.shut()\n"}});
    }
};

// Its type has no `shut`: it is another's, as it is in a saved file, while the function around it
// does not ask whether it is a till.
TEST_F(LspPresumedToBeAnothers, IsSoInATextThatWasEditedToo) {
    edit("cove/door.py", "class Named", "# said\nclass Named");
    const auto till = spot("cove/till.py", "shut");
    EXPECT_EQ(renamed(till), Places{till}) << refusal(till);
    edit("cove/door.py", "    n.shut()", "    if isinstance(n, Till):\n        n.shut()");
    const auto why = refusal(till);
    EXPECT_NE(why.find("cove/door.py:11"), std::string::npos) << why;
}

/// Two of one name, each in a namespace of its own.
class LspRenamedTwice : public LspBuffers {
protected:
    void SetUp() override {
        show(
            {{"bay/rows.ts", "export namespace A {\n  export interface Row { one: number }\n}\n"
                             "export namespace B {\n  export interface Row { two: number }\n}\n"
                             "export function sum(a: A.Row, b: B.Row) { return a.one + b.two; }\n"},
             {"bay/use.ts",
              "import { A, B } from './rows';\n"
              "export function more(a: A.Row, b: B.Row) { return a.one + b.two; }\n"}});
    }
};

TEST_F(LspRenamedTwice, EachHasTheUsesOfItsMembersStill) {
    edit("bay/rows.ts", "Row { one", "Line { one");
    edit("bay/rows.ts", "Row { two", "Entry { two");
    edit("bay/rows.ts", "a: A.Row", "a: A.Line");
    edit("bay/rows.ts", "b: B.Row", "b: B.Entry");
    for (const std::string name : {"one", "two"}) {
        EXPECT_EQ(references(spot("bay/rows.ts", name)), all_of(name));
        EXPECT_EQ(renamed(spot("bay/rows.ts", name)), all_of(name))
            << refusal(spot("bay/rows.ts", name));
    }
}

class LspRenamedByHand : public LspUnsavedRename {};

// The uses that were renamed with it, and those of files that still say the old name.
TEST_F(LspRenamedByHand, AMemberHasTheUsesThatItHad) {
    create("bay/new.ts", "import { Line } from './row';\n"
                         "export function one(line: Line) { return line.price; }\n");
    edit("bay/row.ts", "interface Row", "interface Line");
    edit("bay/row.ts", "rows: Row[]", "rows: Line[]");
    EXPECT_EQ(references(spot("bay/row.ts", "price")), all_of("price"));
}

TEST_F(LspRenamedByHand, AFunctionHasTheUsesInOpenTextsAndThoseUnderItsOldName) {
    edit("bay/base.ts", "function go", "function sail");
    edit("bay/base.ts", "return base.stow()", "return base === null ? sail(base) : base.stow()");
    create("bay/new.ts", "import { sail } from './base';\nsail(null);\n");
    auto places = all_of("sail");
    EXPECT_EQ(references(spot("bay/base.ts", "sail")), places);
    goes_whole("sail", spot("bay/base.ts", "sail"));
}

TEST_F(LspRenamedByHand, AFunctionHasTheUsesOfAFileThatNobodyChanged) {
    edit("bay/row.ts", "function sum", "function total");
    spit(repo() / "bay/till.ts", "import { sum } from './row';\nexport const till = sum([]);\n");
    settle_index();
    auto places = all_of("total");
    places.emplace_back("bay/till.ts", 0, 9);
    places.emplace_back("bay/till.ts", 1, 20);
    std::ranges::sort(places);
    EXPECT_EQ(references(spot("bay/row.ts", "total")), places);
    // It says `sum` there: no edit of `total` is one of it.
    EXPECT_EQ(renamed(spot("bay/row.ts", "total")), std::nullopt);
}

// The index has never read it, and it says the old name all the same.
TEST_F(LspRenamedByHand, AFunctionHasTheUsesOfATextThatWasNeverSavedUnderItsOldName) {
    create("bay/till.ts", "import { sum } from './row';\nexport const till = sum([]);\n");
    create("bay/own.ts", "function sum() { return 1; }\nsum();\n");
    edit("bay/row.ts", "function sum", "function total");
    const auto total = spot("bay/row.ts", "total");
    EXPECT_EQ(references(total),
              (Places{total, spot("bay/till.ts", "sum"), spot("bay/till.ts", "sum", 1)}));
    EXPECT_EQ(renamed(total), std::nullopt);
}

// It is as long as the one that is gone, and does something else.
TEST_F(LspRenamedByHand, AFunctionOfAnotherBodyThatIsAsLongHasNoUseOfTheOneThatWasDeleted) {
    spit(repo() / "bay/till.ts", "import { sum } from './row';\nexport const till = sum([]);\n");
    settle_index();
    edit("bay/row.ts", "function sum", "function total");
    edit("bay/row.ts", "return all", "return 123");
    const auto total = spot("bay/row.ts", "total");
    EXPECT_EQ(references(total), Places{total});
}

// What both take is the same, and where they stand.
TEST_F(LspRenamedByHand, AFunctionThatWasTypedHasNoUseOfTheOneThatWasDeleted) {
    spit(repo() / "bay/till.ts", "import { sum } from './row';\nexport const till = sum([]);\n");
    settle_index();
    edit("bay/row.ts",
         "function sum(rows: Row[]): number {\n  let all = 0;\n"
         "  for (const row of rows) all += row.price;\n  return all;\n}\n",
         "function clear(rows: Row[]): number {\n  return 0;\n}\n");
    const auto clear = spot("bay/row.ts", "clear");
    EXPECT_EQ(references(clear), Places{clear});
}

} // namespace
} // namespace ulsp::test
