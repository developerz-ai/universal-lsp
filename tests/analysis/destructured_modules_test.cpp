// What `const { load } = ...` and `const all = ...` at the top level of a module declare: a name of
// the file, or one that it imports. Each of them is one of the two, and none is neither: a
// declarator whose module no import knows (`import(`./${name}`)`, `require(path)`) once lost its
// names.
#include "project.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

class DestructuredModules : public ::testing::TestWithParam<std::string_view> {};

INSTANTIATE_TEST_SUITE_P(Languages, DestructuredModules,
                         ::testing::Values("javascript", "typescript", "tsx"),
                         [](const auto& each) { return std::string(each.param); });

TEST_P(DestructuredModules, GiveEachNameToTheFileOrToAnImport) {
    /// `a b < c`: the file has `a` and `b`, and imports `c`.
    const auto names = [](const std::string& text) {
        const auto facts = test::extract(GetParam(), text);
        std::string out;
        const auto add = [&](extract::StrRef name) {
            out += (out.empty() || out.ends_with(' ') ? "" : " ") + std::string(facts.str(name));
        };
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            add(facts.defs.name[d]);
        }
        out += out.empty() ? "< " : " < ";
        for (const auto name : facts.imports.bound_names) {
            add(name);
        }
        return out;
    };

    struct Case {
        std::string text;
        std::string wanted;
    };

    for (const auto& [text, wanted] : {
             Case{"const { a, b: c } = require('./x');\n", "< a c"},
             Case{"const { a } = require(`./x`);\n", "< a"},
             Case{"const { a } = await import('./x');\n", "< a"},
             Case{"export const { a } = await import(`./x`);\n", "< a"},
             Case{"const { a } = await import(`./x/${name}`);\n", "a < "},
             Case{"const { a } = await import(path);\n", "a < "},
             Case{"const { a } = require(`./x/${name}`);\n", "a < "},
             Case{"const { a, b: c } = require(path);\n", "a c < "},
             Case{"const [a, b] = require('./x');\n", "a b < "},
             Case{"const { a } = require('./x').b;\n", "a < "},
             Case{"const { a } = require('./x')(1);\n", "a < "},
             Case{"let { a } = await import('./x').then(pick);\n", "a < "},
             Case{"const a = require('./x');\n", "< a"},
             Case{"const a = require(/* c */ './x');\n", "< a"},
             Case{"const { a } = require(/* c */ './x');\n", "< a"},
             Case{"const { a } = await import(/* c */\n // d\n './x');\n", "< a"},
             Case{"export var a = require(`./x`);\n", "< a"},
             Case{"let a = require('./x'), b = require(path);\n", "b < a"},
             Case{"const a = require(path);\n", "a < "},
             Case{"export const a = require(`./x/${name}`);\n", "a < "},
             Case{"var a = require(join(root, 'x'));\n", "a < "},
             Case{"const a = load('./x');\n", "a < "},
             // Node's, by its other name in a module; and one that is not told from it.
             Case{"const require = createRequire(import.meta.url);\nconst a = require('./x');\n",
                  "require < a"},
             Case{"const require = (x) => x;\nconst a = require('./x');\n", "require < a"},
         }) {
        EXPECT_EQ(names(text), wanted) << text;
    }
}

// A hoisted `var require`, as a file for a browser has it, may be anybody's: what it gives is a
// constant of the file, and no import. Node's own stands where nothing takes its place.
TEST_P(DestructuredModules, TakeWhatTheFilesOwnRequireGivesForItsOwn) {
    const std::string own = "if (!load) { var require = pick(); }\n";
    for (const std::string value : {
             "const a = require('./x');\n",
             "var a = require(`./x`);\n",
             "export let a = require('./x');\n",
             "const { a } = require('./x');\n",
             "const [a] = require('./x');\n",
         }) {
        const auto facts = test::extract(GetParam(), own + value);
        EXPECT_NE(test::find_def(facts, "a"), extract::kNone) << value;
        EXPECT_EQ(facts.imports.size(), 0U) << value;
    }
}

// What is taken of a module by its place in a list is no name of it. The module is imported all the
// same.
TEST_P(DestructuredModules, AreImportedWhereAListTakesThemApart) {
    for (const std::string text : {
             "const [a, b] = require('./x');\n",
             "const [a] = require(`./x`);\n",
             "var [a = 1, ...b] = require('./x');\n",
             "export const [a] = require(/* c */ './x');\n",
             "function go() { const [a] = require('./x'); }\n",
         }) {
        const auto facts = test::extract(GetParam(), text);
        ASSERT_EQ(facts.imports.size(), 1U) << text;
        EXPECT_EQ(facts.str(facts.imports.spec[0]), "./x") << text;
        EXPECT_TRUE(facts.imports.bound_names.empty()) << text;
    }
    const auto own =
        test::extract(GetParam(), "function go(require) { const [a] = require('./x'); }\n");
    EXPECT_EQ(own.imports.size(), 0U);
}

// `Pane` is the module's. What another file's class of that name makes is looked at all the same,
// by a name that nothing here spells: where a rule does not note one, a debug build throws, and a
// save of the other file would leave this one as it was (resolve/table_reads.hpp).
TEST_P(DestructuredModules, AskForAnotherFilesConstructorByItsName) {
    const std::string ending = GetParam() == "javascript" ? ".js"
                               : GetParam() == "tsx"      ? ".tsx"
                                                          : ".ts";
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    EXPECT_NO_THROW(test::load(g, {{"pane" + ending, "export class Pane { constructor(o) {} }\n"},
                                   {"use" + ending, "const { Pane } = require('electron');\n"
                                                    "new Pane({ width: 1 });\n"}}));
}

// `N.fs` of another function is a member of the namespace, whatever gives it.
TEST(NamespaceModules, AreItsMembersToo) {
    for (const std::string_view language : {"typescript", "tsx"}) {
        const auto facts =
            test::extract(language, "namespace N { export const fs = require('fs'); }\n");
        std::string defs;
        for (const auto name : facts.defs.qualified_name) {
            defs += std::string(facts.str(name)) + ";";
        }
        EXPECT_EQ(defs, "N;N.fs;") << language;
    }
}

} // namespace
