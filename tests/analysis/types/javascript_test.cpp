// JavaScript's types: TypeScript's rules without annotations, and what a JSDoc comment
// says in their place (types/doc_types.cpp).
#include "support.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

const std::string kLib = "class Item { area() { return 1 } }\n"
                         "class Repo {\n  find() { return new Item() }\n}\n";

/// The type of `x` after `source`, which gives it one: `const x = ...`.
std::string x(const std::string& source) {
    const auto text = kLib + source + "\n";
    return test::type_at(test::infer_text("javascript", text), text, "x =");
}

TEST(TypesJavaScript, AValueIsWhatMadeIt) {
    EXPECT_EQ(x("const x = new Repo()"), "Repo");
    EXPECT_EQ(x("const x = new Repo().find()"), "Item");
    EXPECT_EQ(x("const x = new Repo().find().area()"), "number");
    EXPECT_EQ(x("const make = () => new Repo()\nconst x = make().find()"), "Item");
    EXPECT_EQ(x("function make() { return new Repo() }\nconst x = make()"), "Repo");
    EXPECT_EQ(x("class Shop { constructor() { this.repo = new Repo() } }\n"
                "const x = new Shop().repo"),
              "Repo");
    EXPECT_EQ(x("const all = [new Repo()]\nconst x = all[0]"), "Repo");
    EXPECT_EQ(x("async function f() { return new Repo() }\n"
                "async function g() { const x = await f() }"),
              "Repo");
}

TEST(TypesJavaScript, WhatNothingProvesIsUnknown) {
    EXPECT_EQ(x("function f(repo) { const x = repo }"), "<none>");
    EXPECT_EQ(x("let r = new Repo()\nr = new Item()\nconst x = r"), "<none>");
    EXPECT_EQ(x("const x = anything()"), "<none>");
}

TEST(TypesJavaScript, ADocCommentIsAnAnnotation) {
    for (const std::string type : {"Repo", "!Repo", " Repo ", "(Repo)"}) {
        EXPECT_EQ(x("/** @type {" + type + "} */\nlet r\nconst x = r"), "Repo") << type;
    }
    EXPECT_EQ(x("/** @type {Repo} */ let r\nconst x = r.find()"), "Item") << "on one line";
    for (const std::string type : {"?Repo", "Repo|null", "Repo | undefined"}) {
        EXPECT_EQ(x("/** @type {" + type + "} */\nlet r\nconst x = r?.find()"), "Item | undefined")
            << type;
    }
    for (const std::string tag : {"@return", "@returns"}) {
        EXPECT_EQ(x("/**\n * Makes one.\n * " + tag +
                    " {Repo} it\n */\nfunction f(a) { return a }\n"
                    "const x = f()"),
                  "Repo");
    }
    const std::string param = "/**\n * @param {number} n\n * @param {Repo} r the repo\n */\n";
    EXPECT_EQ(x(param + "function f(n, r) { const x = r.find() }"), "Item");
    EXPECT_EQ(x(param + "export const f = (n, r) => { const x = r.find() }"), "Item");
    EXPECT_EQ(x(param + "export default function (n, r) { const x = r.find() }"), "Item");
    EXPECT_EQ(x(param + "exports.f = async function (n, r) { const x = r.find() }"), "Item");
    EXPECT_EQ(x("class Shop {\n  " + param + "  save(n, r) { const x = r.find() }\n}"), "Item");
    EXPECT_EQ(x("class Shop {\n  /** @type {Repo} */\n  repo = null\n"
                "  run() { const x = this.repo.find() }\n}"),
              "Item");
    EXPECT_EQ(x("class Shop {\n  constructor(r) {\n    /** @type {Repo} */\n    this.repo = r\n"
                "  }\n  run() { const x = this.repo.find() }\n}"),
              "Item");
}

// Which one is above, the tree says: text may have the signs of one anywhere.
TEST(TypesJavaScript, ADocCommentIsTheOneInTheTree) {
    const std::string param = "/** @param {Repo} r */\n";
    EXPECT_EQ(x("/** Of src/*.js. @param {Repo} r */\nfunction f(r) { const x = r }"), "Repo");
    EXPECT_EQ(x("let s = '/** @param {Item} r'\n" + param + "function f(r) { const x = r }"),
              "Repo");
    EXPECT_EQ(x("let s = '/** @param {Repo} r'\n/* a */\nfunction f(r) { const x = r }"), "<none>");
    EXPECT_EQ(x(param + "declare function f(r) { const x = r }"), "Repo") << "a word between";
}

TEST(TypesJavaScript, ADocCommentSaysNothingElsewhere) {
    const std::string param = "/** @param {Repo} r */\n";
    EXPECT_EQ(x(param + "let other\nfunction f(r) { const x = r }"), "<none>")
        << "the comment is of the line below it";
    EXPECT_EQ(x(param + "function f(repo) { const x = repo }"), "<none>") << "another name";
    EXPECT_EQ(x("/** @param {Repo} r.inner */\nfunction f(r) { const x = r }"), "<none>");
    EXPECT_EQ(x("/* @param {Repo} r */\nfunction f(r) { const x = r }"), "<none>")
        << "no doc comment";
    for (const std::string type :
         {"Repo|Item", "Array<Repo>", "Repo[]", "*", "any", "{ find: Repo }", "typeof Repo"}) {
        EXPECT_EQ(x("/** @type {" + type + "} */\nlet r = new Repo()\nconst x = r"), "<none>")
            << type << ": it is not read, so nothing is certain";
    }
}

} // namespace
