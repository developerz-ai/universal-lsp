// A method that is written in another file than its class: Go's `func (r *Repo) Find()`, Swift's
// `extension Repo`, C++'s `void Till::open() {}`. It is of the class that this name means where it
// is written, never of another module's of the name, and what stands in a constant or a function
// called so is no class's (members_apart.cpp).
#include "edge_cases.hpp"

#include <map>
#include <string>
#include <utility>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;
using Files = std::map<std::string, std::string>;

class MembersApart : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(MembersApart, AreOfTheClassThatTheirFileMeans) {
    const auto& c = GetParam();
    if (c.expected == "certain") {
        EXPECT_EQ(test::edge(c), "certain") << c.what;
    } else {
        EXPECT_NE(test::edge(c), "certain") << c.what;
    }
}

EdgeCase of(const char* what, Files files, std::string from, std::string to,
            std::string expected = "certain") {
    return {what, std::move(files), std::move(from), std::move(to), std::move(expected)};
}

/// `use` of what kit.ts exports as `Kit`, beside another module's `Kit`.
EdgeCase script(const char* what, const std::string& kit, const std::string& other,
                const std::string& use = "k: Kit) { k.gone(); }") {
    return of(what,
              {{"kit.ts", "export " + kit + "\n"},
               {"other.ts", "export " + other + "\n"},
               {"use.ts", "import { Kit } from './kit';\nexport function run(" + use + "\n"}},
              "use.ts:run", "other.ts:Kit.gone", "a guess");
}

INSTANTIATE_TEST_SUITE_P(
    AnotherModules, MembersApart,
    ::testing::Values(script("a constant, and an interface", "interface Kit { size: number }",
                             "const Kit = { gone() {} };"),
                      script("a class", "class Kit { own() {} }", "const Kit = { gone() {} };"),
                      script("an alias", "type Kit = { size: number };",
                             "const Kit = { gone() {} };"),
                      script("a variable that a call makes", "class Kit { own() {} }",
                             "let Kit = make({ gone() {} });"),
                      script("the class itself", "class Kit { own() {} }",
                             "const Kit = { gone() {} };", ") { Kit.gone(); }"),
                      script("a constant that is an interface too",
                             "interface Kit { size: number }\nexport const Kit = { own() {} };",
                             "const Kit = { gone() {} };", ") { Kit.gone(); }"),
                      script("a function with one in it", "class Kit { own() {} }",
                             "function Kit() { function gone() {} }"),
                      of("Python: a function with one in it",
                         {{"kit.py", "class Kit:\n    def own(self): ...\n"},
                          {"other.py", "def Kit():\n    def gone(): ...\n    return gone\n"},
                          {"use.py", "from kit import Kit\n\n\ndef run(k: Kit):\n    k.gone()\n"}},
                         "use.py:run", "other.py:Kit.gone", "a guess")));

const Files kGo{
    {"go.mod", "module x\n"},
    {"a/repo.go", "package a\n\ntype Repo struct{ Lib }\n"},
    {"a/find.go", "package a\n\nfunc (r *Repo) Find() {}\n\nfunc (r *Repo) Gone() {}\n"},
    {"a/repo_test.go", "package a_test\n\ntype Repo struct{ Lib }\n\n"
                       "func own(r *Repo) { r.Gone() }\n"},
    {"b/repo.go", "package b\n\ntype Repo struct{ Lib }\n"},
    {"d/repo.go", "package d\n\nimport \"x/a\"\n\ntype Repo = a.Repo\n"},
    {"b/find.go", "package b\n\nfunc (r *Repo) Find() {}\n"},
    {"c/use.go", "package c\n\nimport (\n\t\"x/a\"\n\t\"x/b\"\n\t\"x/d\"\n)\n\n"
                 "type In struct{ a.Repo }\n\n"
                 "func other(r *b.Repo) { r.Gone() }\n\n"
                 "func same(r *b.Repo) { r.Find() }\n\n"
                 "func right(r *a.Repo) { r.Gone() }\n\n"
                 "func again(r *d.Repo) { r.Gone() }\n\n"
                 "func below(i *In) { i.Gone() }\n"}};

INSTANTIATE_TEST_SUITE_P(
    OfGo, MembersApart,
    ::testing::Values(of("of another package", kGo, "c/use.go:other", "a/find.go:Repo.Gone",
                         "a guess"),
                      of("of the package that a test is of", kGo, "a/repo_test.go:own",
                         "a/find.go:Repo.Gone", "a guess"),
                      of("where both have it", kGo, "c/use.go:same", "b/find.go:Repo.Find"),
                      of("in a file of the package", kGo, "c/use.go:right", "a/find.go:Repo.Gone"),
                      of("that an alias hands on", kGo, "c/use.go:again", "a/find.go:Repo.Gone"),
                      of("that is embedded", kGo, "c/use.go:below", "a/find.go:Repo.Gone")));

const Files kSwift{
    {"Package.swift",
     "// swift-tools-version:5.5\nimport PackageDescription\nlet package = Package(name: \"x\", "
     "targets: [.target(name: \"A\"), .target(name: \"B\"), .target(name: \"C\", dependencies: "
     "[\"A\", \"B\", \"D\"]), .target(name: \"D\", dependencies: [\"A\", \"B\"])])\n"},
    {"Sources/A/Repo.swift",
     "public struct Repo { }\npublic struct Till { }\npublic struct Desk { }\n"},
    {"Sources/A/Find.swift", "extension Repo { public func gone() {} }\n"
                             "extension Till { public func far() {} }\n"
                             "extension Desk { public func low() {} }\n"},
    {"Sources/B/Repo.swift", "import A\npublic struct Repo { }\npublic typealias Desk = A.Desk\n"},
    {"Sources/D/Third.swift", "import A\nextension Repo { public func third() {} }\n"
                              "extension Till { public func added() {} }\n"},
    {"Sources/D/Lost.swift", "extension Repo { public func lost() {} }\n"},
    {"Sources/C/One.swift", "import B\nimport D\nfunc own(r: Repo) { r.gone() }\n"
                            "func third(r: Repo) { r.third() }\nfunc again(d: Desk) { d.low() }\n"},
    {"Sources/C/Two.swift", "import A\nimport D\nfunc right(r: Repo) { r.gone() }\n"
                            "func extended(r: Repo) { r.third() }\n"
                            "func whose(r: Repo) { r.lost() }\n"
                            "func only(t: Till) { t.far() }\nfunc added(t: Till) { t.added() }\n"}};

INSTANTIATE_TEST_SUITE_P(
    OfSwift, MembersApart,
    ::testing::Values(of("of the module it is in", kSwift, "Sources/C/One.swift:own",
                         "Sources/A/Find.swift:Repo.gone", "a guess"),
                      of("of the module that it imports", kSwift, "Sources/C/One.swift:third",
                         "Sources/D/Third.swift:Repo.third", "a guess"),
                      of("of whichever, where its file shows none", kSwift,
                         "Sources/C/Two.swift:whose", "Sources/D/Lost.swift:Repo.lost", "a guess"),
                      of("in a file of the module", kSwift, "Sources/C/Two.swift:right",
                         "Sources/A/Find.swift:Repo.gone"),
                      of("in a third module", kSwift, "Sources/C/Two.swift:extended",
                         "Sources/D/Third.swift:Repo.third"),
                      of("that an alias hands on", kSwift, "Sources/C/One.swift:again",
                         "Sources/A/Find.swift:Desk.low"),
                      of("where one type has the name", kSwift, "Sources/C/Two.swift:only",
                         "Sources/A/Find.swift:Till.far"),
                      of("the same, in a third module", kSwift, "Sources/C/Two.swift:added",
                         "Sources/D/Third.swift:Till.added")));

/// A class that declares its methods by a macro, in two headers of one name.
const Files kCpp{
    {"a/till.hpp", "namespace m {\nclass Row;\nclass Till { public: void own(); METHODS };\n}\n"
                   "#include \"till.inl\"\n"},
    {"a/till.inl", "inline void m::Till::near() {}\n"},
    {"a/till.cpp", "#include \"till.hpp\"\nvoid m::Till::own() {}\nvoid m::Till::late() {}\n"},
    {"a/row.cpp", "#include \"till.hpp\"\nvoid m::Row::far() {}\n"},
    {"b/till.hpp", "namespace m {\nclass Till { public: void other(); METHODS };\n}\n"},
    {"b/till.cpp", "#include \"till.hpp\"\nvoid m::Till::gone() {}\n"},
    {"b/lost.cpp", "#include <gen/till.hpp>\nvoid m::Till::lost() {}\n"},
    {"use.cpp", "#include \"a/till.hpp\"\nvoid other(m::Till& t) { t.gone(); }\n"
                "void whose(m::Till& t) { t.lost(); }\nvoid within(m::Till& t) { t.near(); }\n"
                "void right(m::Till& t) { t.late(); }\nvoid declared(m::Row& r) { r.far(); }\n"}};

INSTANTIATE_TEST_SUITE_P(
    OfCpp, MembersApart,
    ::testing::Values(
        of("of the class that its file includes", kCpp, "use.cpp:other", "b/till.cpp:m::Till::gone",
           "a guess"),
        of("of whichever, where its file shows none", kCpp, "use.cpp:whose",
           "b/lost.cpp:m::Till::lost", "a guess"),
        of("in what the class's file includes", kCpp, "use.cpp:within", "a/till.inl:m::Till::near"),
        of("and that is this one", kCpp, "use.cpp:right", "a/till.cpp:m::Till::late"),
        of("of one that is declared alone", kCpp, "use.cpp:declared", "a/row.cpp:m::Row::far")));

const Files kRuby{{"a.rb", "class Repo\n  def own; end\nend\n"},
                  {"b.rb", "class Repo\n  def find; end\nend\n"},
                  {"c.rb", "Shelf = Struct.new(:a) do\n  def gone; end\nend\n"},
                  {"d.rb", "class Shelf\n  def late; end\nend\n"},
                  {"use.rb", "def again\n  Repo.new.find\nend\n\ndef made\n  Shelf.new.gone\nend\n"
                             "\ndef both\n  Shelf.new.late\nend\n"}};

INSTANTIATE_TEST_SUITE_P(
    OfRuby, MembersApart,
    ::testing::Values(of("of a class opened again", kRuby, "use.rb:again", "b.rb:Repo::find"),
                      of("of one that a constant holds", kRuby, "use.rb:made", "c.rb:Shelf::gone"),
                      of("of that one opened again", kRuby, "use.rb:both", "d.rb:Shelf::late")));

} // namespace
