// Which file a Sass module is: the partial of its name, the file, or what a directory has as an
// index (resolve/imports_sass.cpp).
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis {
namespace {

using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin());
    test::load(g, files);
    return test::reference_edges(g);
}

TEST(SassPartials, AModuleIsFoundInItsPartial) {
    const Files sheets{{"css/main.scss", "@use \"theme/colors\";\n@use 'base.scss';\n"},
                       {"css/theme/_colors.scss", "$red: red;\n"},
                       {"css/_base.scss", "$blue: blue;\n"}};
    const auto found = edges(sheets);
    EXPECT_NE(found.find("css/main.scss -imports[resolved]-> css/theme/_colors.scss\n"),
              std::string::npos)
        << found;
    EXPECT_NE(found.find("css/main.scss -imports[resolved]-> css/_base.scss\n"), std::string::npos)
        << found;
}

// "It's not clear which file to import", says Sass, and takes neither.
TEST(SassPartials, OfAFileAndAPartialOfItsNameNoneIsProven) {
    for (const auto& [file, partial] : {std::pair{"colors.scss", "_colors.scss"},
                                        std::pair{"colors/index.scss", "colors/_index.scss"}}) {
        const Files sheets{{"main.scss", "@use \"colors\";\n"},
                           {file, "$red: red;\n"},
                           {partial, "$red: blue;\n"}};
        const auto found = edges(sheets);
        EXPECT_EQ(found.find("main.scss -imports["), std::string::npos) << found;
    }
}

// Sass looks in a directory of the name last, and there for a partial or a file as well.
TEST(SassPartials, AnIndexOfTheDirectoryIsLast) {
    for (const std::vector<std::string>& there : {std::vector<std::string>{"colors/_index.scss"},
                                                  {"colors/index.scss"},
                                                  {"_colors.scss", "colors/_index.scss"},
                                                  {"_colors.scss", "colors/index.scss"},
                                                  {"colors.scss", "colors/_index.scss"}}) {
        Files sheets{{"main.scss", "@use \"theme/colors\";\n"}};
        for (const auto& path : there) {
            sheets["theme/" + path] = "$red: red;\n";
        }
        EXPECT_EQ(edges(sheets), "main.scss -imports[resolved]-> theme/" + there.front() + "\n");
    }
}

// With its ending the name is a file's or a partial's, and a directory called so is none of it.
TEST(SassPartials, ANameWithItsEndingIsNoDirectory) {
    for (const std::string index : {"index.scss", "_index.scss"}) {
        const Files sheets{{"main.scss", "@use \"colors.scss\";\n"},
                           {"colors.scss/" + index, "$red: red;\n"}};
        EXPECT_EQ(edges(sheets).find("main.scss -imports["), std::string::npos) << edges(sheets);
        auto partial = sheets;
        partial["_colors.scss"] = "$red: red;\n";
        EXPECT_EQ(edges(partial), "main.scss -imports[resolved]-> _colors.scss\n");
    }
}

// The import says no `_`: what waits for the partial has to be told by its name.
TEST(SassPartials, APartialThatComesLater) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin());
    test::load(g, {{"main.scss", "@use \"colors\";\n"}});
    test::feed(g, "_colors.scss", "$red: red;\n");
    g.settle();
    const auto found = test::reference_edges(g);
    EXPECT_NE(found.find("main.scss -imports[resolved]-> _colors.scss\n"), std::string::npos)
        << found;
    test::load(g, {{"far.scss", "@use \"lamps\";\n"}, {"lamps/_index.scss", "$dim: dim;\n"}});
    test::feed(g, "_lamps.scss", "$dim: dim;\n");
    g.settle();
    const auto then = test::reference_edges(g);
    EXPECT_NE(then.find("far.scss -imports[resolved]-> _lamps.scss\n"), std::string::npos) << then;
    EXPECT_EQ(then.find("far.scss -imports[resolved]-> lamps/"), std::string::npos) << then;
}

} // namespace
} // namespace ulsp::analysis
