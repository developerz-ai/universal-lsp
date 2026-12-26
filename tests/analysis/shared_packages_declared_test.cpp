// What makes two languages share packages is what their plugins say, so a third joins by its
// own; what one file sees of another follows each change; and how an accessor is spelled.
#include "analysis/resolve/accessors.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;
using Names = std::vector<std::string>;

std::vector<std::string> edges_of(const graph::CodeGraph& g, const std::string& file) {
    std::vector<std::string> out;
    for (const auto& e : g.dump_edges()) {
        if (e.starts_with(file + ":") && e.find(" -contains[") == std::string::npos) {
            out.push_back(e.substr(file.size() + 1));
        }
    }
    std::ranges::sort(out);
    return out;
}

/// Java, Kotlin and a third language, which no line of C++ knows: Java's grammar and queries
/// under an id of its own, in `family`.
parse::LanguageRegistry with_a_third(const std::string& family) {
    const auto& builtin = parse::LanguageRegistry::builtin();
    auto third = builtin.find("java")->spec();
    third.id = "brew";
    third.extensions = {".brew"};
    third.aliases = {};
    third.interpreters = {};
    third.file_names = {};
    third.types = nullptr;
    third.rules.receivers.family = family;
    return parse::LanguageRegistry(
        {builtin.find("java")->spec(), builtin.find("kotlin")->spec(), std::move(third)});
}

void load(graph::CodeGraph& g, const parse::LanguageRegistry& registry, const Files& files) {
    for (const auto& [path, text] : files) {
        const auto* language = registry.detect(path, text);
        ASSERT_NE(language, nullptr) << path;
        g.upsert(path, resolve::in_memory(std::make_shared<const extract::FileFacts>(
                           test::extract(language->id(), text, registry))));
    }
    g.settle();
}

const Files kThree{
    {"p/Jay.java", "package p;\npublic class Jay { }\nclass Uses extends Brew { }\n"},
    {"p/Kay.kt", "package p\nopen class Kay\nclass Also : Brew()\nfun top() {}\n"},
    {"p/Brew.brew", "package p;\npublic class Brew { }\nclass A extends Jay { }\n"
                    "class B extends Kay { }\nclass C { void f() { KayKt.top(); } }\n"}};

TEST(SharedPackagesDeclared, AThirdLanguageJoinsByWhatItsPluginSays) {
    const auto registry = with_a_third("jvm");
    graph::CodeGraph g{registry, test::kFixtureRoot};
    load(g, registry, kThree);
    EXPECT_EQ(edges_of(g, "p/Brew.brew"),
              (Names{"A -extends[resolved]-> p/Jay.java:Jay", "B -extends[resolved]-> p/Kay.kt:Kay",
                     "C.f -calls[resolved]-> p/Kay.kt:top"}));
    EXPECT_EQ(edges_of(g, "p/Jay.java"), (Names{"Uses -extends[resolved]-> p/Brew.brew:Brew"}));
    EXPECT_EQ(edges_of(g, "p/Kay.kt"), (Names{"Also -extends[resolved]-> p/Brew.brew:Brew"}));
}

TEST(SharedPackagesDeclared, OneOutsideTheFamilySeesNothing) {
    for (const std::string family : {"", "other"}) {
        SCOPED_TRACE(family);
        const auto registry = with_a_third(family);
        graph::CodeGraph g{registry, test::kFixtureRoot};
        load(g, registry, kThree);
        EXPECT_EQ(edges_of(g, "p/Brew.brew"), Names{});
        EXPECT_EQ(edges_of(g, "p/Jay.java"), Names{});
        EXPECT_EQ(edges_of(g, "p/Kay.kt"), Names{});
    }
}

/// What a change leaves is what the files give when they are all new.
void expect_as_new(const graph::CodeGraph& g, const Files& files) {
    graph::CodeGraph fresh{parse::LanguageRegistry::builtin(), test::kFixtureRoot};
    test::load(fresh, files);
    EXPECT_EQ(g.dump_edges(), fresh.dump_edges());
}

TEST(SharedPackagesUpdates, EachChangeReachesTheOtherLanguage) {
    Files files{{"p/Jay.java", "package p;\nclass Jay extends Kay {\n"
                               "  int f(Kay k) { return k.getSize(); }\n"
                               "  void g() { UtilKt.top(); Tools.top(); }\n}\n"},
                // It names nothing that a new file declares: `size` is another word.
                {"p/Far.java", "package p;\nclass Far { void h() { any().getSize(); } }\n"},
                {"p/Other.java", "package p;\nclass Other { Jay j; }\n"}};
    graph::CodeGraph g{parse::LanguageRegistry::builtin(), test::kFixtureRoot};
    test::load(g, files);
    EXPECT_EQ(edges_of(g, "p/Jay.java"), Names{});

    const auto put = [&](const std::string& path, const std::string& text) {
        SCOPED_TRACE(path + ": " + text);
        files[path] = text;
        test::load(g, {{path, text}});
        expect_as_new(g, files);
    };
    const auto calls_top = [&] {
        return std::ranges::count(edges_of(g, "p/Jay.java"),
                                  "Jay.g -calls[resolved]-> p/util.kt:top");
    };
    // The first file of the second language.
    put("p/Kay.kt", "package p\nopen class Kay(val size: Int)\n");
    EXPECT_EQ(edges_of(g, "p/Jay.java"), (Names{"Jay -extends[resolved]-> p/Kay.kt:Kay",
                                                "Jay.f -reads[resolved]-> p/Kay.kt:Kay.size",
                                                "Jay.f -references[resolved]-> p/Kay.kt:Kay"}));
    EXPECT_EQ(edges_of(g, "p/Far.java"),
              Names{"Far.h -reads_candidate[heuristic of 1]-> p/Kay.kt:Kay.size"});
    put("p/Kay.kt", "package p\nopen class Kay(val length: Int)\n"); // no getSize() any more
    put("p/Kay.kt", "package p\nopen class Kay(private val size: Int)\n");
    put("p/Kay.kt", "package p\nopen class Kay(val size: Int)\n");
    put("p/util.kt", "package p\nfun top() {}\n");
    EXPECT_EQ(calls_top(), 1);
    put("p/util.kt", "@file:JvmName(\"Tools\")\npackage p\nfun top() {}\n");
    EXPECT_EQ(calls_top(), 1); // by the other name
    put("p/util.kt", "@file:JvmName(\"Else\")\npackage p\nfun top() {}\n");
    EXPECT_EQ(calls_top(), 0);
    put("p/util.kt", "package q\nfun top() {}\n");
    EXPECT_EQ(calls_top(), 0);

    // The last file of the second language takes with it all that was seen through it.
    for (const std::string path : {"p/util.kt", "p/Kay.kt"}) {
        files.erase(path);
        g.remove(path);
        g.settle();
        expect_as_new(g, files);
    }
    EXPECT_EQ(edges_of(g, "p/Jay.java"), Names{});
}

TEST(Accessors, AMethodIsThatOfThePropertiesItCanSpell) {
    using resolve::properties_of;
    EXPECT_EQ(properties_of("getSize"), (Names{"size", "Size"}));
    EXPECT_EQ(properties_of("setSize"), (Names{"size", "Size", "isSize"}));
    EXPECT_EQ(properties_of("isOpen"), Names{"isOpen"});
    for (const auto* none : {"get", "set", "is", "getaway", "setup", "island", "size", ""}) {
        EXPECT_EQ(properties_of(none), Names{}) << none;
    }
}

TEST(Accessors, APropertyIsReadAndWrittenByEitherSpelling) {
    using resolve::accessor_of;
    EXPECT_EQ(resolve::getters_of("url"), (Names{"getUrl", "getURL"}));
    EXPECT_EQ(resolve::getters_of("htmlPage"), (Names{"getHtmlPage", "getHTMLPage"}));
    EXPECT_EQ(resolve::getters_of("isOpen"), (Names{"getIsOpen", "getISOpen", "isOpen"}));
    EXPECT_EQ(resolve::setters_of("isOpen"), (Names{"setIsOpen", "setISOpen", "setOpen"}));
    EXPECT_EQ(resolve::getters_of(""), Names{});
    EXPECT_TRUE(accessor_of("getURL", "url"));
    EXPECT_TRUE(accessor_of("setOpen", "isOpen"));
    EXPECT_FALSE(accessor_of("getSize", "sizes"));
    EXPECT_FALSE(accessor_of("size", "size"));
}

} // namespace
