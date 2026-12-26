// What a typed spec names (indexer::resolve_symbol): each language's own way to
// qualify a name, the end of a longer one, a name led by its module or package,
// and a file given by the end of its path. Several of the same fit: all of them, and
// which of those are one symbol (indexer::named_symbols).
#include "engine/index/queries.hpp"
#include "index_fixture.hpp"

#include <algorithm>
#include <vector>

namespace ulsp::test {
namespace {

class SymbolSpec : public IndexFixture {
protected:
    void SetUp() override {
        fs::remove_all(repo());
        spit(repo() / "internal/store/conn.go",
             "package store\n\ntype Conn struct{}\n\nfunc New() *Conn { return &Conn{} }\n\n"
             "func (c *Conn) Close() {}\n");
        spit(repo() / "internal/queue/queue.go", "package queue\n\nfunc New() int { return 1 }\n");
        spit(repo() / "src/palette.rs", "pub mod named {\n    pub struct Color;\n    impl Color {\n"
                                        "        pub fn red() -> Color { Color }\n    }\n}\n");
        spit(repo() / "src/store/mod.rs", "pub fn open_all() {}\n");
        spit(repo() / "app/repo.py",
             "class Repo:\n    def find(self):\n        return 1\n\n\ndef load():\n    return 2\n");
        spit(repo() / "app/__init__.py", "def boot():\n    return 1\n");
        spit(repo() / "lib/shop.rb",
             "module Shop\n  class Cart\n    def total\n      1\n    end\n  end\nend\n");
        spit(repo() / "tools/repo.py", "def load():\n    return 3\n");
        spit(repo() / "java/com/acme/Order.java",
             "package com.acme;\n\npublic class Order {\n    void ship() {}\n}\n");
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    /// `path:line` of each symbol the spec names, sorted.
    std::vector<std::string> named(const std::string& spec) const {
        std::vector<std::string> out;
        for (const auto row : indexer::resolve_symbol(*snap_, spec)) {
            const auto v = indexer::view(*snap_, snap_->row_node(row));
            out.push_back(v.path + ":" + std::to_string(v.line));
        }
        std::ranges::sort(out);
        return out;
    }

    /// Each symbol the spec names, as the `path:line` of its rows, sorted.
    std::vector<std::vector<std::string>> symbols(const std::string& spec) const {
        std::vector<std::vector<std::string>> out;
        for (const auto& rows : indexer::named_symbols(*snap_, spec)) {
            auto& places = out.emplace_back();
            for (const auto row : rows) {
                const auto v = indexer::view(*snap_, snap_->row_node(row));
                places.push_back(v.path + ":" + std::to_string(v.line));
            }
            std::ranges::sort(places);
        }
        std::ranges::sort(out);
        return out;
    }

    void reopen() {
        index_.reset();
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

using Places = std::vector<std::string>;
using Symbols = std::vector<Places>;

TEST_F(SymbolSpec, TheEndOfAQualifiedNameNamesIt) {
    EXPECT_EQ(named("Color::red"), Places{"src/palette.rs:4"});
    EXPECT_EQ(named("Cart#total"), Places{"lib/shop.rb:3"});
    EXPECT_EQ(named("Cart.total"), Places{"lib/shop.rb:3"});
    EXPECT_EQ(named("Shop::Cart"), Places{"lib/shop.rb:2"});
    EXPECT_EQ(named("Repo.find"), Places{"app/repo.py:2"});
}

TEST_F(SymbolSpec, AModuleOrPackageQualifiesANameItHolds) {
    EXPECT_EQ(named("store.New"), Places{"internal/store/conn.go:5"});
    EXPECT_EQ(named("store.Conn.Close"), Places{"internal/store/conn.go:7"});
    EXPECT_EQ(named("store.(*Conn).Close"), Places{"internal/store/conn.go:7"});
    EXPECT_EQ(named("repo.Repo"), Places{"app/repo.py:1"});
    EXPECT_EQ(named("app.repo.Repo.find"), Places{"app/repo.py:2"});
    EXPECT_EQ(named("app.Repo"), Places{"app/repo.py:1"});
    EXPECT_EQ(named("app.boot"), Places{"app/__init__.py:1"});
    EXPECT_EQ(named("crate::store::open_all"), Places{"src/store/mod.rs:1"});
    EXPECT_EQ(named("com.acme.Order"), Places{"java/com/acme/Order.java:3"});
    EXPECT_EQ(named("com.acme.Order.ship"), Places{"java/com/acme/Order.java:4"});
}

TEST_F(SymbolSpec, AFileIsGivenByItsPathOrTheEndOfIt) {
    EXPECT_EQ(named("app/repo.py:Repo"), Places{"app/repo.py:1"});
    EXPECT_EQ(named("app/repo.py:find"), Places{"app/repo.py:2"});
    EXPECT_EQ(named("conn.go:New"), Places{"internal/store/conn.go:5"});
    EXPECT_EQ(named("store/conn.go:Conn.Close"), Places{"internal/store/conn.go:7"});
}

// `repo.py` at the root is that file, not every file that ends so.
TEST_F(SymbolSpec, AWholePathNamesThatFileAlone) {
    spit(repo() / "repo.py", "def load():\n    return 1\n");
    index_.reset();
    index_ = open();
    snap_ = index_->settle().snapshot;
    EXPECT_EQ(named("repo.py:load"), Places{"repo.py:1"});
    EXPECT_EQ(named("tools/repo.py:load"), Places{"tools/repo.py:1"});
}

TEST_F(SymbolSpec, SeveralThatFitAlikeAreAllNamed) {
    EXPECT_EQ(named("repo.load"), (Places{"app/repo.py:6", "tools/repo.py:1"}));
    EXPECT_EQ(named("repo.py:load"), (Places{"app/repo.py:6", "tools/repo.py:1"}));
    EXPECT_EQ(named("New"), (Places{"internal/queue/queue.go:3", "internal/store/conn.go:5"}));
}

// Agents spell a name as its language, its docs or its stack traces do.
TEST_F(SymbolSpec, OneNameHoweverItsSeparatorsAreWritten) {
    spit(repo() / "User.php", "<?php\nnamespace App\\Models;\n\n"
                              "class User { function find() {} }\nfunction boot() {}\n");
    spit(repo() / "shape.lua", "local Shape = {}\nfunction Shape:area() end\nreturn Shape\n");
    spit(repo() / "base.js", "class Base {\n  #secret = 1;\n  get() { return this.#secret; }\n}\n");
    index_.reset();
    index_ = open();
    snap_ = index_->settle().snapshot;
    for (const auto* spec :
         {"App\\Models\\User::find", "\\App\\Models\\User::find", "App.Models.User.find",
          "App\\Models\\User#find", "App::Models::User::find", "User::find",
          "User.php:App\\Models\\User::find"}) {
        EXPECT_EQ(named(spec), Places{"User.php:4"}) << spec;
    }
    EXPECT_EQ(named("App\\Models\\boot"), Places{"User.php:5"});
    EXPECT_EQ(named("App\\Models"), Places{"User.php:2"});
    for (const auto* spec : {"Shape:area", "Shape.area", "Shape#area", "shape.lua:Shape:area"}) {
        EXPECT_EQ(named(spec), Places{"shape.lua:2"}) << spec;
    }
    EXPECT_EQ(named("Base.#secret"), Places{"base.js:2"});
}

// A route and a heading are names as a whole, whatever separators they hold.
// A service object has both, one of which makes the other's object.
TEST_F(SymbolSpec, RubysNotationSaysWhoseMethodItIs) {
    spit(repo() / "app/publish.rb", "class Publish\n"
                                    "  def self.call = new.call\n"
                                    "  def call = 1\n"
                                    "  def self.latest = 2\n"
                                    "  def title = 3\n"
                                    "end\n");
    spit(repo() / "app/tidy.rb", "module Tidy\n  module_function\n\n  def call = 1\nend\n");
    spit(repo() / "app/store.ts", "export class Store {\n  open() {}\n  static make() {}\n}\n");
    reopen();
    for (const auto* spec :
         {"Publish.call", "Publish::call", "::Publish.call", "app/publish.rb:Publish.call"}) {
        EXPECT_EQ(named(spec), Places{"app/publish.rb:2"}) << spec;
    }
    EXPECT_EQ(named("Publish#call"), Places{"app/publish.rb:3"});
    EXPECT_EQ(named("call").size(), 3U) << "a name alone says nothing of it";
    const auto other = [&](const std::string& spec) {
        return indexer::other_side(*snap_, spec, indexer::resolve_symbol(*snap_, spec).at(0));
    };
    const auto notation = [&](const std::string& spec) {
        return indexer::method_notation(*snap_, indexer::resolve_symbol(*snap_, spec).at(0));
    };
    // The one there is, and that it is the other.
    EXPECT_EQ(named("Publish#latest"), Places{"app/publish.rb:4"});
    EXPECT_TRUE(other("Publish#latest"));
    EXPECT_EQ(notation("Publish#latest"), "Publish.latest");
    EXPECT_EQ(named("Publish.title"), Places{"app/publish.rb:5"});
    EXPECT_TRUE(other("Publish.title"));
    EXPECT_EQ(notation("Publish.title"), "Publish#title");
    for (const auto* spec : {"Publish.call", "Publish#call", "Publish#title", "Tidy.call",
                             "app/publish.rb:title", "Shop::Cart", "Store.open", "Store#open",
                             "Store.make", "Store#make", "Repo.find", "Order#ship"}) {
        EXPECT_FALSE(other(spec)) << spec;
    }
    EXPECT_EQ(named("Store.open"), Places{"app/store.ts:2"});
    EXPECT_EQ(named("Store#make"), Places{"app/store.ts:3"});
}

TEST_F(SymbolSpec, ANameThatHoldsASeparatorIsAskedForAsItIs) {
    spit(repo() / "app.js", "const app = express();\napp.get('/feed.xml/:id', (req) => req);\n");
    spit(repo() / "notes.md", "# Step 1: build.it\n\ntext\n\n# Repo.find\n\ntext\n");
    index_.reset();
    index_ = open();
    snap_ = index_->settle().snapshot;
    EXPECT_EQ(named("GET /feed.xml/:id"), Places{"app.js:2"});
    EXPECT_EQ(named("Step 1: build.it"), Places{"notes.md:1"});
    EXPECT_EQ(named("Repo.find"), Places{"app/repo.py:2"}) << "the method, not what is said of it";
}

// A plan that shows the class before it is written, and a guide that quotes it after.
TEST_F(SymbolSpec, AnExampleInADocumentIsNoRivalOfTheProgram) {
    spit(repo() / "docs/plan.md", "# Plan\n\n```python\nclass Repo:\n    def find(self):\n"
                                  "        return 2\n\n\ndef only_here():\n    return 1\n```\n\n"
                                  "```ruby\nmodule Shop\n  class Cart\n    def total\n    end\n"
                                  "  end\nend\n```\n");
    reopen();
    EXPECT_EQ(named("Repo"), Places{"app/repo.py:1"});
    EXPECT_EQ(named("repo"), Places{"app/repo.py:1"}) << "in another case";
    EXPECT_EQ(named("Repo.find"), Places{"app/repo.py:2"});
    EXPECT_EQ(named("Shop::Cart"), Places{"lib/shop.rb:2"});
    EXPECT_EQ(named("Cart#total"), Places{"lib/shop.rb:3"});
    EXPECT_EQ(symbols("Repo"), Symbols{{"app/repo.py:1"}}) << "nothing to choose from";
    EXPECT_EQ(named("docs/plan.md:Repo"), Places{"docs/plan.md:4"}) << "asked for by its path";
    EXPECT_EQ(named("only_here"), Places{"docs/plan.md:9"}) << "the one there is";
}

// Two documents: neither is the program, and nothing says which is meant.
TEST_F(SymbolSpec, TwoExamplesOfOneNameAreTwoSymbols) {
    const std::string example = "```python\ndef sample():\n    return 1\n```\n";
    spit(repo() / "docs/a.md", example);
    spit(repo() / "docs/b.md", example);
    reopen();
    EXPECT_EQ(symbols("sample"), (Symbols{{"docs/a.md:2"}, {"docs/b.md:2"}}));
}

// An answer about one of two symbols is an answer to another question than the one
// asked, so whoever asks for one must know that there are two.
TEST_F(SymbolSpec, OneNameInTwoFilesIsTwoSymbols) {
    EXPECT_EQ(symbols("New"),
              (Symbols{{"internal/queue/queue.go:3"}, {"internal/store/conn.go:5"}}));
    EXPECT_EQ(symbols("store.New"), (Symbols{{"internal/store/conn.go:5"}}));
    EXPECT_EQ(symbols("no_such_name"), Symbols{});
}

TEST_F(SymbolSpec, OverloadsADeclarationAndAConstructorAreOneSymbol) {
    spit(repo() / "src/wheel.hpp", "#pragma once\nstruct Wheel {\n    Wheel(int spokes);\n"
                                   "    int spin(int turns);\n};\n");
    spit(repo() / "src/wheel.cpp", "#include \"wheel.hpp\"\nWheel::Wheel(int spokes) {}\n"
                                   "int Wheel::spin(int turns) { return turns; }\n");
    spit(repo() / "java/com/acme/Till.java",
         "package com.acme;\n\npublic class Till {\n    Till(int cash) {}\n"
         "    void add(int cash) {}\n    void add(String note) {}\n}\n");
    reopen();
    EXPECT_EQ(symbols("spin"), (Symbols{{"src/wheel.cpp:3", "src/wheel.hpp:4"}}));
    EXPECT_EQ(symbols("Wheel"),
              (Symbols{{"src/wheel.cpp:2", "src/wheel.hpp:2", "src/wheel.hpp:3"}}));
    EXPECT_EQ(symbols("Till"),
              (Symbols{{"java/com/acme/Till.java:3", "java/com/acme/Till.java:4"}}));
    EXPECT_EQ(symbols("add"),
              (Symbols{{"java/com/acme/Till.java:5", "java/com/acme/Till.java:6"}}));
}

// `cut/1` and `cut/2` of one module are two functions, and Elixir's people say which.
TEST_F(SymbolSpec, ANameWithTheNumberOfItsArguments) {
    spit(repo() / "lib/text.ex", "defmodule Text do\n  def cut([a | _]), do: a\n"
                                 "  def cut([]), do: nil\n  def cut(a, b), do: {a, b}\n"
                                 "  def fit(a, by \\\\ 1)\n  def fit(a, 1), do: a\n"
                                 "  def fit(a, by), do: {a, by}\n  def a / b, do: {a, b}\nend\n");
    spit(repo() / "test/text_test.exs", "defmodule TextTest do\n  use ExUnit.Case\n"
                                        "  describe \"cut/2\" do\n  end\nend\n");
    reopen();
    EXPECT_EQ(named("Text.cut/2"), Places{"lib/text.ex:4"});
    EXPECT_EQ(named("cut/2"), Places{"lib/text.ex:4"});
    EXPECT_EQ(named("text.ex:cut/2"), Places{"lib/text.ex:4"});
    EXPECT_EQ(named("Text.cut/1"), (Places{"lib/text.ex:2", "lib/text.ex:3"}));
    EXPECT_EQ(named("Text.cut/3"), Places{});
    EXPECT_EQ(named("Text.fit/1"), (Places{"lib/text.ex:5", "lib/text.ex:6", "lib/text.ex:7"}))
        << "a default is that of every clause";
    EXPECT_EQ(named("Text.fit/1"), named("Text.fit/2"));
    EXPECT_EQ(named("Text.cut/x"), Places{});
    EXPECT_EQ(named("Repo.find/1"), Places{}) << "no part of a name in Python";
}

// The best ranked one first, as in resolve_symbol: a list shows it on top.
TEST_F(SymbolSpec, TheSymbolsKeepTheOrderOfTheirBestRow) {
    const auto rows = indexer::resolve_symbol(*snap_, "New");
    const auto named = indexer::named_symbols(*snap_, "New");
    ASSERT_EQ(rows.size(), 2U);
    ASSERT_EQ(named.size(), 2U);
    EXPECT_EQ(named[0].front(), rows[0]);
    EXPECT_EQ(named[1].front(), rows[1]);
}

// Every constant of a Java enum calls its constructor, which so ranks above the enum.
TEST_F(SymbolSpec, ATypeComesBeforeItsConstructor) {
    spit(repo() / "java/com/acme/Paint.java",
         "package com.acme;\n\nenum Paint {\n    RED(1), GREEN(2), BLUE(3);\n\n"
         "    Paint(int code) {}\n}\n");
    spit(repo() / "src/wheel.hpp", "#pragma once\nstruct Wheel {\n    Wheel(int spokes);\n};\n");
    spit(repo() / "src/wheel.cpp", "#include \"wheel.hpp\"\nWheel::Wheel(int spokes) {}\n"
                                   "void a() { Wheel(1); }\nvoid b() { Wheel(2); }\n");
    reopen();
    const auto first = [&](const std::string& spec) {
        const auto v = indexer::view(
            *snap_, snap_->row_node(indexer::named_symbols(*snap_, spec).front().front()));
        return v.path + ":" + std::to_string(v.line);
    };
    EXPECT_EQ(first("Paint"), "java/com/acme/Paint.java:3");
    EXPECT_EQ(first("Wheel"), "src/wheel.hpp:2");
    EXPECT_EQ(first("Paint.Paint"), "java/com/acme/Paint.java:6");
}

TEST_F(SymbolSpec, AQualifierNothingAnswersToNamesNothing) {
    EXPECT_EQ(named("cache.New"), Places{});
    EXPECT_EQ(named("Cart.find"), Places{});
    EXPECT_EQ(named("other/repo.py:Repo"), Places{});
    EXPECT_EQ(named("internal.New"), Places{}) << "New stands in packages below internal";
    EXPECT_EQ(named("::Cart"), Places{}) << "not a global name";
    EXPECT_EQ(named("."), Places{});
}

} // namespace
} // namespace ulsp::test
