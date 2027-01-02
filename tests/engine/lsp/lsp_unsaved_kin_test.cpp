// What declares, implements or overrides what, while one of the two is in a text that nobody saved:
// it is told by what the text means, a trait, a header, the parameters, and never by the name
// alone.
#include "lsp_unsaved_fixture.hpp"

namespace ulsp::test {
namespace {

class LspUnsavedKin : public LspBuffers {
protected:
    void SetUp() override {
        show({{"hull/a/util.h", "#pragma once\nstatic inline int moor(void) { return 1; }\n"},
              {"hull/b/util.h", "#pragma once\nstatic inline int spare(void) { return 2; }\n"},
              {"hull/a/haul.h", "#pragma once\nint tow(void);\n"},
              {"lib/till.rb", "class Till\n  def open\n    1\n  end\nend\n"},
              {"rust/Cargo.toml", "[package]\nname = \"quay\"\nversion = \"0.1.0\"\n"},
              {"rust/src/lib.rs", "pub mod a;\npub mod b;\npub mod store;\npub mod new;\n"},
              {"rust/src/a.rs", "pub trait Load {\n    fn load(&self) -> u8;\n}\n"},
              {"rust/src/b.rs", "pub trait Load {\n    fn load(&self) -> u8;\n}\n"},
              {"rust/src/store.rs", "pub struct Store;\n"},
              {"bay/base.ts", "export class Base {\n  open() { return 1; }\n}\n"},
              {"bay/hull.ts", "export class Hull {\n  heel() { return 1; }\n}\n"
                              "export class Keel extends Hull {\n}\n"
                              "export class Fin extends Keel {\n  heel() { return 2; }\n}\n"},
              {"bay/deck.ts", "export class Deck { trim() { return 1; } }\n"
                              "export class Spar extends Deck { trim() { return 2; } }\n"
                              "export class Boom extends Spar { trim() { return 3; } }\n"
                              "export class Gaff extends Boom { trim() { return 4; } }\n"},
              {"quay/Base.java", "package quay;\nclass Base {\n  void step(int a) {}\n}\n"},
              {"quay/Mine.java", "package quay;\nclass Mine extends Base {\n}\n"},
              {"quay/Own.java",
               "package quay;\nclass Own extends Base {\n  void step(int a) {}\n}\n"},
              {"cove/Port.cs", "namespace Cove;\npublic class Port {\n"
                               "  public virtual void Dock() { }\n}\n"},
              {"cove/Pier.cs", "namespace Cove;\npublic class Pier : Port {\n}\n"},
              {"cove/__init__.py", ""},
              {"cove/fast.py", "class Till:\n    def veer(self):\n        return 1\n"},
              {"cove/slow.py", "class Till:\n    pass\n"},
              {"cove/mid.py", "from cove.fast import Till\n\n\nclass Mid(Till):\n    pass\n"},
              {"cove/low.py", "from cove.mid import Mid\n\ntry:\n    from cove.fast import Till\n"
                              "except ImportError:\n    from cove.slow import Till\n\n\n"
                              "class Low(Till, Mid):\n    pass\n"},
              {"port/go.mod", "module port\n"},
              {"port/hauler.go", "package port\n\ntype Hauler interface {\n\tPull() int\n"
                                 "\tShut() int\n}\n"},
              {"port/store.go", "package port\n\ntype Store struct{}\n"},
              {"port/shut.go", "package port\n\nfunc (s *Store) Shut() int { return 1 }\n"},
              {"port/winch.go", "package port\n\ntype Winch struct{}\n"},
              {"dock/Ark.kt", "package dock\nopen class Ark(a: Int) {\n}\n"},
              {"dock/Sub.kt",
               "package dock\nclass Sub : Ark {\n  constructor() : super(1) {\n  }\n}\n"}});
    }

    Places implementations(const Loc& from) {
        const auto& [path, line, character] = from;
        const Reply r = request("textDocument/implementation", at(uri(path), line, character));
        EXPECT_EQ(r.error(), 0) << r.message();
        return locations(r);
    }

    Places callers(const Loc& from) {
        const auto& [path, line, character] = from;
        return hierarchy_ends("incomingCalls", path, line, character);
    }
};

// Both headers are called `util.h`, and the file includes the other one.
TEST_F(LspUnsavedKin, AFunctionOfAHeaderThatIsNotIncludedIsAnother) {
    create("hull/main.c", "#include \"b/util.h\"\nstatic int moor(void) { return 3; }\n"
                          "int go(void) { return moor(); }\n");
    const Places own{spot("hull/main.c", "moor"), spot("hull/main.c", "moor", 1)};
    EXPECT_EQ(renamed(spot("hull/main.c", "moor")), own) << refusal(spot("hull/main.c", "moor"));
    EXPECT_EQ(renamed(spot("hull/a/util.h", "moor")), (Places{spot("hull/a/util.h", "moor")}))
        << refusal(spot("hull/a/util.h", "moor"));
}

TEST_F(LspUnsavedKin, AFunctionThatAnIncludedHeaderDeclaresIsThatOne) {
    create("hull/haul.c", "#include \"a/haul.h\"\nint tow(void) { return 3; }\n");
    for (const auto& from : all_of("tow")) { // from the one that was typed too
        EXPECT_EQ(renamed(from), all_of("tow")) << refusal(from);
    }
}

// Ruby's `class Till` again: whether it is that one, or another of its name, no text says.
TEST_F(LspUnsavedKin, ATypeThatIsOpenedAgainStopsTheRenameFromEither) {
    create("lib/more.rb", "class Till\n  def open\n    2\n  end\nend\n");
    for (const std::string name : {"Till", "open"}) {
        const auto saved = refusal(spot("lib/till.rb", name));
        EXPECT_NE(saved.find("lib/more.rb:"), std::string::npos) << saved;
        const auto typed = refusal(spot("lib/more.rb", name));
        EXPECT_NE(typed.find("lib/till.rb:"), std::string::npos) << typed;
    }
}

// `a::Load` and `b::Load`: the path of the `impl` says which.
TEST_F(LspUnsavedKin, AMethodOfAnImplIsOfTheTraitThatItsPathMeans) {
    create("rust/src/new.rs", "use crate::b;\nuse crate::store::Store;\n"
                              "impl b::Load for Store {\n    fn load(&self) -> u8 { 1 }\n}\n");
    const auto a = spot("rust/src/a.rs", "load");
    const auto b = spot("rust/src/b.rs", "load");
    const auto own = spot("rust/src/new.rs", "load");
    EXPECT_EQ(renamed(a), Places{a}) << refusal(a);
    EXPECT_EQ(renamed(b), (Places{b, own})) << refusal(b);
    EXPECT_EQ(renamed(own), (Places{b, own})) << refusal(own);
    EXPECT_EQ(implementations(a), Places{});
    EXPECT_EQ(implementations(b), Places{own});
}

// Go says nowhere that a type has all that an interface asks for, and a part of it may be in any
// file of the package.
TEST_F(LspUnsavedKin, AMethodIsOfAnInterfaceByAllThatItsPackageHas) {
    const auto pull = spot("port/hauler.go", "Pull");
    edit("port/winch.go", "struct{}\n", "struct{}\n\nfunc (w *Winch) Pull() int { return 1 }\n");
    EXPECT_EQ(renamed(pull), Places{pull}) << refusal(pull); // what has no `Shut` is no hauler
    edit("port/store.go", "struct{}\n", "struct{}\n\nfunc (s *Store) Pull() int { return 1 }\n");
    EXPECT_EQ(renamed(pull), std::nullopt);
    EXPECT_NE(refusal(pull).find("port/store.go:5"), std::string::npos) << refusal(pull);
}

TEST_F(LspUnsavedKin, AClassInAFileThatWasNeverSavedImplements) {
    create("bay/new.ts", "import { Base } from './base';\nexport class Late extends Base {\n"
                         "  open() { return 2; }\n}\n");
    EXPECT_EQ(implementations(spot("bay/base.ts", "Base")), Places{spot("bay/new.ts", "Late")});
    EXPECT_EQ(implementations(spot("bay/base.ts", "open")), Places{spot("bay/new.ts", "open")});
}

// The one of a class that is built on another in turn is that one's.
TEST_F(LspUnsavedKin, AnOverloadImplementsNothing) {
    const auto step = spot("quay/Base.java", "step");
    EXPECT_EQ(implementations(step), Places{spot("quay/Own.java", "step")});
    edit("quay/Mine.java", "{\n}", "{\n  void step(String b) {}\n}");
    EXPECT_EQ(implementations(step), Places{spot("quay/Own.java", "step")});
    edit("quay/Mine.java", "{\n", "{\n  void step(int c) {}\n");
    create("quay/Late.java",
           "package quay;\nclass Late extends Mine {\n  void step(int d) {}\n}\n");
    EXPECT_EQ(implementations(step),
              (Places{spot("quay/Mine.java", "step"), spot("quay/Own.java", "step")}));
    edit("quay/Own.java", " extends Base", "");
    EXPECT_EQ(implementations(step), Places{spot("quay/Mine.java", "step")});
}

// Another package does not see `void step(int a)` of a class, and has one of its own by the name.
TEST_F(LspUnsavedKin, AMethodOfAnotherPackageOverridesNoneThatIsItsPackages) {
    create("cove/Far.java", "package cove;\nimport quay.Base;\nclass Far extends Base {\n"
                            "  public void step(int a) {}\n}\n");
    EXPECT_EQ(implementations(spot("quay/Base.java", "step")),
              Places{spot("quay/Own.java", "step")});
    edit("quay/Base.java", "  void step", "  protected void step");
    EXPECT_EQ(implementations(spot("quay/Base.java", "step")),
              (Places{spot("cove/Far.java", "step"), spot("quay/Own.java", "step")}));
}

// An interface may ask for a `static` one, which hides none of it.
TEST_F(LspUnsavedKin, AStaticMethodIsWhatAnInterfaceOfCsharpAsksFor) {
    create("cove/Tide.cs", "namespace Cove;\npublic interface ITide {\n"
                           "  static abstract void Run();\n}\npublic class Ebb : ITide {\n"
                           "  public static void Run() { }\n}\n");
    EXPECT_EQ(implementations(spot("cove/Tide.cs", "Run")), Places{spot("cove/Tide.cs", "Run", 1)});
}

// C# wants the word: without it the method is the class's own.
TEST_F(LspUnsavedKin, AMethodThatHidesOneImplementsNothing) {
    const auto dock = spot("cove/Port.cs", "Dock");
    edit("cove/Pier.cs", "{\n}", "{\n  public new void Dock() { }\n}");
    EXPECT_EQ(implementations(dock), Places{});
    EXPECT_EQ(renamed(dock), Places{dock}) << refusal(dock);
    edit("cove/Pier.cs", "public new", "public override");
    EXPECT_EQ(implementations(dock), Places{spot("cove/Pier.cs", "Dock")});
    EXPECT_EQ(renamed(dock), (Places{spot("cove/Pier.cs", "Dock"), dock})) << refusal(dock);
}

// What the index says to override the first overrides the one that was typed in between.
TEST_F(LspUnsavedKin, AMethodThatWasTypedInBetweenHasThoseBelowIt) {
    const auto heel = spot("bay/hull.ts", "heel");
    EXPECT_EQ(implementations(heel), Places{spot("bay/hull.ts", "heel", 1)});
    edit("bay/hull.ts", "extends Hull {\n", "extends Hull {\n  heel() { return 3; }\n");
    EXPECT_EQ(implementations(heel), Places{spot("bay/hull.ts", "heel", 1)});
    EXPECT_EQ(implementations(spot("bay/hull.ts", "heel", 1)),
              Places{spot("bay/hull.ts", "heel", 2)});
}

// And what the index says to override one that is no more overrides the one above that.
TEST_F(LspUnsavedKin, AMethodBelowOneThatWasDeletedIsOfTheOneAbove) {
    const auto trim = spot("bay/deck.ts", "trim");
    const auto first = [&] { return Places{spot("bay/deck.ts", "trim", 1)}; };
    EXPECT_EQ(implementations(trim), first());
    edit("bay/deck.ts", "Spar extends Deck { trim() { return 2; } }", "Spar extends Deck { }");
    EXPECT_EQ(implementations(trim), first()); // the one of `Boom`
    edit("bay/deck.ts", "Boom extends Spar { trim()", "Boom extends Spar { veer()");
    EXPECT_EQ(implementations(trim), first()); // the one of `Gaff`
    edit("bay/deck.ts", "Spar extends Deck { }", "Spar extends Deck { trim() { return 2; } }");
    EXPECT_EQ(implementations(trim), first());
}

// No name in the text says what `super(1)` calls: whether it is there still has to be looked at.
TEST_F(LspUnsavedKin, ACallOfTheBaseThatWasDeletedIsNone) {
    const auto ark = spot("dock/Ark.kt", "Ark");
    EXPECT_EQ(callers(ark), Places{spot("dock/Sub.kt", "constructor")});
    edit("dock/Sub.kt", "class Sub", "// said\nclass Sub");
    EXPECT_EQ(callers(ark), Places{spot("dock/Sub.kt", "constructor")});
    edit("dock/Sub.kt", " : super(1)", "");
    EXPECT_EQ(callers(ark), Places{});
}

// The way to a base that a `try` leaves open is not the only one: through the class beside it there
// is one that is proven.
TEST_F(LspUnsavedKin, ABaseIsAsSureAsTheSurestWayToIt) {
    edit("cove/low.py", "    pass", "    def veer(self):\n        return 2");
    const auto veer = spot("cove/fast.py", "veer");
    EXPECT_EQ(renamed(veer), (Places{veer, spot("cove/low.py", "veer")})) << refusal(veer);
}

/// A trait of one name in two modules, and an `impl` whose `use` says which.
class LspUnsavedTraits : public LspUnsavedKin {
protected:
    void SetUp() override {
        show(
            {{"rust/Cargo.toml", "[package]\nname = \"quay\"\nversion = \"0.1.0\"\n"},
             {"rust/src/lib.rs", "pub mod a;\npub mod b;\npub mod store;\npub mod api;\n"
                                 "pub mod hold;\npub mod two;\npub mod tub;\n"},
             {"rust/src/a.rs", "pub trait Load {\n    fn load(&self) -> u8;\n}\n"
                               "pub trait Stow {\n    fn stow(&self) -> u8;\n}\n"
                               "pub trait Moor {\n    fn moor(&self) -> u8;\n}\n"},
             {"rust/src/b.rs", "pub trait Load {\n    fn load(&self) -> u8;\n}\n"
                               "pub trait Stow {\n    fn stow(&self) -> u8;\n}\n"
                               "pub trait Moor {\n    fn moor(&self) -> u8;\n}\n"},
             {"rust/src/api.rs", "pub use crate::a::Stow;\n"},
             {"rust/src/two.rs", "pub mod api {\n    pub use crate::a::Moor;\n}\n"
                                 "pub mod spare {\n    pub use crate::b::Moor;\n}\n"},
             {"rust/src/tub.rs", "use crate::two::api;\npub struct Tub;\n"
                                 "impl api::Moor for Tub {\n    fn moor(&self) -> u8 { 1 }\n}\n"},
             {"rust/src/hold.rs", "use crate::api;\npub struct Hold;\n"
                                  "impl api::Stow for Hold {\n    fn stow(&self) -> u8 { 1 }\n}\n"},
             {"rust/src/store.rs", "use crate::a::Load;\npub struct Store;\n"
                                   "impl Load for Store {\n    fn load(&self) -> u8 { 1 }\n}\n"}});
    }
};

TEST_F(LspUnsavedTraits, AMethodIsOfTheTraitThatIsUsedNow) {
    const auto a = spot("rust/src/a.rs", "load");
    const auto b = spot("rust/src/b.rs", "load");
    EXPECT_EQ(implementations(a), Places{spot("rust/src/store.rs", "load")});
    edit("rust/src/store.rs", "use", "// said\nuse");
    EXPECT_EQ(implementations(a), Places{spot("rust/src/store.rs", "load")});
    edit("rust/src/store.rs", "crate::a", "crate::b");
    EXPECT_EQ(implementations(a), Places{});
    EXPECT_EQ(implementations(b), Places{spot("rust/src/store.rs", "load")});
}

// The file with the `impl` is as it was: another one says by now what its path leads to.
TEST_F(LspUnsavedTraits, AMethodIsOfTheTraitThatAnotherFileHandsOnNow) {
    const auto a = spot("rust/src/a.rs", "stow");
    const auto b = spot("rust/src/b.rs", "stow");
    const auto own = spot("rust/src/hold.rs", "stow");
    EXPECT_EQ(implementations(a), Places{own});
    edit("rust/src/api.rs", "pub use", "// said\npub use");
    EXPECT_EQ(implementations(a), Places{own});
    edit("rust/src/api.rs", "crate::a", "crate::b");
    EXPECT_EQ(implementations(a), Places{});
    EXPECT_EQ(implementations(b), Places{own});
    // The index has the other two together still: no rename writes what is of neither by now.
    for (const auto& from : {a, b}) {
        EXPECT_EQ(renamed(from), std::nullopt);
        EXPECT_NE(refusal(from).find("rust/src/hold.rs:4"), std::string::npos) << refusal(from);
    }
}

// Each `use` says what it did, in a module of another name.
TEST_F(LspUnsavedTraits, AMethodIsOfTheTraitThatItsModuleHandsOnNow) {
    const auto a = spot("rust/src/a.rs", "moor");
    const auto own = spot("rust/src/tub.rs", "moor");
    EXPECT_EQ(implementations(a), Places{own});
    edit("rust/src/two.rs", "mod api", "mod held"); // and no `api` is there
    EXPECT_EQ(renamed(a), std::nullopt);
    EXPECT_NE(refusal(a).find("rust/src/tub.rs:4"), std::string::npos) << refusal(a);
    edit("rust/src/two.rs", "mod spare", "mod api");
    EXPECT_EQ(implementations(a), Places{});
    EXPECT_EQ(implementations(spot("rust/src/b.rs", "moor")), Places{own});
}

} // namespace
} // namespace ulsp::test
