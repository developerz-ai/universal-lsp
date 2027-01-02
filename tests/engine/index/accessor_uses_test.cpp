// A property and the methods another language has for it (index/accessor_uses.cpp): the uses
// that spell the other name are sites of the symbol, and no rename of it may miss them.
#include "engine/index/callers.hpp"
#include "name_uses_fixture.hpp"

#include <cstdint>
#include <limits>
#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

class AccessorUses : public NameUses {
protected:
    /// `path:line as`, of the certain ones.
    std::set<std::string> spelled(const std::vector<indexer::ReferenceSite>& sites) const {
        std::set<std::string> out;
        for (const auto& site : sites) {
            out.insert(at(site.file, site.line) + " " + site.as + (site.certain ? "" : "?"));
        }
        return out;
    }

    std::set<std::string> by_other_names(const std::string& spec) const {
        return spelled(indexer::alias_sites(*snap_, node(spec)));
    }

    std::set<std::string> accessors(const std::string& spec) const {
        return spelled(indexer::accessor_sites(*snap_, node(spec)));
    }
};

const Files kProperty{
    {"p/Kay.kt", "package p\nopen class Kay(open var size: Int) {\n"
                 "  fun own(): Int { return size }\n}\n"},
    {"p/Use.java",
     "package p;\nclass Use {\n  int a(Kay k) { return k.getSize(); }\n"
     "  void b(Kay k) { k.setSize(1); }\n  int size() { return 1; }\n"
     "  int c() { return any().getSize(); }\n}\n"
     "class More extends Kay {\n  @Override public int getSize() { return 2; }\n}\n"}};

TEST_F(AccessorUses, APropertyIsUsedByItsGetterAndSetter) {
    load(kProperty);
    EXPECT_EQ(by_other_names("p/Kay.kt:Kay.size"),
              (std::set<std::string>{"p/Use.java:3 getSize", "p/Use.java:4 setSize",
                                     "p/Use.java:6 getSize?"}));
    // What a rename of it leaves behind: the method that overrides its getter too.
    EXPECT_EQ(accessors("p/Kay.kt:Kay.size"),
              (std::set<std::string>{"p/Use.java:3 getSize", "p/Use.java:4 setSize",
                                     "p/Use.java:6 getSize?", "p/Use.java:9 getSize"}));
    EXPECT_EQ(accessors("p/Use.java:More.getSize"), (std::set<std::string>{"p/Kay.kt:2 size"}));
    EXPECT_EQ(accessors("p/Kay.kt:Kay.own"), std::set<std::string>{});
    EXPECT_EQ(accessors("p/Kay.kt:Kay"), std::set<std::string>{});
}

const Files kGetter{{"p/Jay.java", "package p;\npublic class Jay {\n  private String name;\n"
                                   "  public String getName() { return name; }\n"
                                   "  public void setName(String n) { name = n; }\n"
                                   "  String f() { return getName(); }\n}\n"},
                    {"p/Use.kt", "package p\nfun a(j: Jay): String { return j.name }\n"
                                 "fun b(j: Jay) { j.name = \"\" }\n"
                                 "fun c(j: Jay): String { return j.getName() }\n"}};

TEST_F(AccessorUses, AGetterIsUsedAsAProperty) {
    load(kGetter);
    EXPECT_EQ(by_other_names("p/Jay.java:Jay.getName"), (std::set<std::string>{"p/Use.kt:2 name"}));
    EXPECT_EQ(by_other_names("p/Jay.java:Jay.setName"),
              (std::set<std::string>{"p/Use.kt:3 name?"}));
    EXPECT_EQ(listed("p/Jay.java:Jay.getName"),
              (std::set<std::string>{"p/Jay.java:6", "p/Use.kt:4"}));
}

/// `@JvmName` gives a definition another name in Java, and the resolver does not follow it: a
/// use by it is told as unexplained, where "none found" would send a deletion off.
TEST_F(AccessorUses, AUseByTheNameAnAnnotationGivesIsTold) {
    load({{"p/util.kt", "package p\n@JvmName(\"other\")\nfun top(): Int { return 1 }\n"
                        "@JvmName(\"still\")\nfun unused(): Int { return 1 }\n"
                        "class Kay(@get:JvmName(\"wide\") val width: Int) {\n"
                        "  @get:JvmName(\"large\")\n  val size: Int = 1\n}\n"},
          {"p/U.java", "package p;\nclass U {\n  int a() { return UtilKt.other(); }\n"
                       "  int b(Kay k) { return k.large(); }\n"
                       "  int c(Kay k) { return k.wide(); }\n  int large() { return 1; }\n"
                       "  int d() { return large(); }\n}\n"}});
    const auto elsewhere = [&](const std::string& spec) {
        std::set<std::string> out;
        const auto uses = scan(spec);
        for (const auto& use : uses.elsewhere) {
            out.insert(at(use.file, use.line) + " " + use.code);
        }
        EXPECT_EQ(uses.none(), out.empty()) << spec;
        EXPECT_FALSE(uses.accessors) << spec; // the annotation keeps the name
        return out;
    };
    EXPECT_EQ(elsewhere("p/util.kt:top"),
              (std::set<std::string>{"p/U.java:3 int a() { return UtilKt.other(); }"}));
    EXPECT_EQ(elsewhere("p/util.kt:Kay.size"),
              (std::set<std::string>{"p/U.java:4 int b(Kay k) { return k.large(); }"}));
    EXPECT_EQ(elsewhere("p/util.kt:Kay.width"),
              (std::set<std::string>{"p/U.java:5 int c(Kay k) { return k.wide(); }"}));
    EXPECT_EQ(elsewhere("p/util.kt:unused"), std::set<std::string>{});
}

/// What was indexed of a file says nothing of what it holds since: a use may be there now, and
/// "none found" would send a deletion off.
TEST_F(AccessorUses, AFileSavedSinceItWasIndexedIsNotJudgedByWhatItWas) {
    load({{"p/util.kt", "package p\n@JvmName(\"other\")\nfun top(): Int { return 1 }\n"},
          {"p/U.java", "package p;\nclass U {\n  int a() { return 1; }\n}\n"}});
    ASSERT_TRUE(scan("p/util.kt:top").complete);
    spit(repo() / "p/U.java", "package p;\nclass U {\n  int a() { return UtilKt.other(); }\n}\n");
    const auto uses = scan("p/util.kt:top");
    EXPECT_FALSE(uses.complete);
    EXPECT_EQ(uses.unread, 1U);
    spit(repo() / "p/U.java", "package p;\nclass U {\n  int another() { return 1; }\n}\n");
    EXPECT_TRUE(scan("p/util.kt:top").complete) << "the name is not in it";
}

/// `affected` asks for every symbol of a file at once. Each had a pass of its own over the files,
/// and past the deadline asked the disk of every one of them all the same.
TEST_F(AccessorUses, OnePassOverTheFilesIsForAllTheNames) {
    constexpr int many = 40;
    std::string util = "package p\n";
    Files files;
    for (int i = 0; i < many; ++i) {
        const auto n = std::to_string(i);
        util += "@JvmName(\"other" + n + "\")\nfun top" + n + "(): Int { return 1 }\n";
        files.emplace_back("p/U" + n + ".java", "package p;\nclass U" + n +
                                                    " {\n  int a() { return UtilKt.other" + n +
                                                    "(); }\n}\n");
    }
    files.emplace_back("p/util.kt", util);
    load(files);
    std::vector<std::uint32_t> nodes;
    for (int i = 0; i < many; ++i) {
        nodes.push_back(node("p/util.kt:top" + std::to_string(i)));
    }
    int polls = 0;
    int left = std::numeric_limits<int>::max();
    const auto ask = [&] {
        polls = 0;
        return indexer::unexplained_uses(
            *snap_, nodes, {.root = repo(), .expired = [&] { return ++polls > left; }});
    };
    const auto all = ask();
    EXPECT_LT(polls, many * many / 2) << "one for each symbol and file is " << many * many;
    for (int i = 0; i < many; ++i) {
        const auto& uses = all[static_cast<std::size_t>(i)];
        ASSERT_EQ(uses.elsewhere.size(), 1U) << i;
        EXPECT_EQ(at(uses.elsewhere[0].file, uses.elsewhere[0].line),
                  "p/U" + std::to_string(i) + ".java:3");
        EXPECT_EQ(uses.elsewhere, scan("p/util.kt:top" + std::to_string(i)).elsewhere);
        EXPECT_TRUE(uses.complete);
    }
    (void)ask();      // with every place known, as it is for the next one
    left = polls - 5; // five files before the end
    std::size_t cut = 0;
    for (const auto& uses : ask()) {
        EXPECT_FALSE(uses.complete);
        EXPECT_GT(uses.unread, 0U);
        cut += uses.elsewhere.empty() ? 1U : 0U;
    }
    EXPECT_GT(cut, 0U);
    EXPECT_EQ(polls, left + 1) << "nothing is asked for after the deadline";
}

/// Past the cap the resolver guesses no more, for an accessor as for any name.
TEST_F(AccessorUses, AnAccessorTooManyHaveIsToldAllTheSame) {
    std::string many = "package q;\n";
    for (int i = 0; i < 40; ++i) {
        many += "class C" + std::to_string(i) + " { int getSize() { return 1; } }\n";
    }
    auto files = kProperty;
    files.emplace_back("q/Many.java", many);
    load(files);
    const auto uses = scan("p/Kay.kt:Kay.size");
    ASSERT_EQ(uses.elsewhere.size(), 1U);
    EXPECT_EQ(at(uses.elsewhere[0].file, uses.elsewhere[0].line), "p/Use.java:6");
    EXPECT_TRUE(uses.accessors);
}

// `x.size` runs `getSize()` where the language has it so, Kotlin of what Java declares. In TSX, or
// in Scala, it is another member: no use of the getter, however many have either name.
TEST_F(AccessorUses, AGetterIsNoPropertyInALanguageWithoutAccessors) {
    Files files{{"web/box.ts", "class Box {\n  getSize() { return 1; }\n}\nnew Box();\n"},
                {"web/page.tsx", "export const f = (x: any) => x.size;\n"},
                {"p/Jay.java", "package p;\nclass Jay {\n  int getSize() { return 1; }\n}\n"},
                {"p/use.scala", "package p\nobject Use {\n  def f(x: Any) = any(x).size\n}\n"}};
    std::string many;
    for (int i = 0; i < 40; ++i) {
        many += "export class C" + std::to_string(i) + " { size = 1; }\n";
    }
    files.emplace_back("web/many.ts", many);
    load(files);
    for (const auto* getter : {"web/box.ts:Box.getSize", "p/Jay.java:Jay.getSize"}) {
        EXPECT_TRUE(scan(getter).elsewhere.empty()) << getter;
    }
}

// Of what is renamed together one of them has the place: for 2,000 each line was copied 2,000
// times.
TEST_F(AccessorUses, OfWhatIsRenamedTogetherAPlaceIsKeptOnce) {
    Files files{{"Use.cs", "[Audit]\nclass Use {}\n"}};
    std::vector<std::string> names;
    for (const std::string space : {"Bow", "Hold", "Keel"}) {
        files.emplace_back(space + ".cs",
                           "namespace " + space +
                               " {\n  class AuditAttribute : System.Attribute {}\n}\n");
        names.push_back(space + ".cs:AuditAttribute");
    }
    load(files);
    std::vector<std::uint32_t> nodes;
    for (const auto& name : names) {
        nodes.push_back(node(name));
    }
    indexer::NameScan scan{.root = repo(), .limit = 100, .again = true};
    const auto listed = [&] {
        std::size_t places = 0;
        for (const auto& uses : indexer::unexplained_uses(*snap_, nodes, scan)) {
            places += uses.unexplained.size();
        }
        return places;
    };
    EXPECT_EQ(listed(), 3U);
    scan.as_one = true;
    EXPECT_EQ(listed(), 1U);
}

} // namespace
} // namespace ulsp::test
