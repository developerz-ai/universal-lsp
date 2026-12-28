// What a change reads of a workspace a cache saved (resolve::Saved): the files it touches, not
// the files there are. That the answers are right all the same, random_saves_test.cpp holds.
#include "fresh_graph.hpp"
#include "restored.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

/// Counts whose resolution, and so whose record, was asked for.
class Watched final : public graph::SavedGraph {
public:
    explicit Watched(std::shared_ptr<const graph::SavedGraph> saved) : of_(std::move(saved)) {}

    std::set<std::string> read() const {
        std::set<std::string> out;
        for (const auto file : read_) {
            out.emplace(of_->path(file));
        }
        return out;
    }

    resolve::FileId files() const override { return of_->files(); }

    std::string_view path(resolve::FileId file) const override { return of_->path(file); }

    std::string_view language(resolve::FileId file) const override { return of_->language(file); }

    std::shared_ptr<const resolve::FactsSource> facts(resolve::FileId file) const override {
        read_.insert(file);
        return of_->facts(file);
    }

    resolve::FileResolution resolution(resolve::FileId file) const override {
        read_.insert(file);
        return of_->resolution(file);
    }

    bool may_have(resolve::FileId file, std::string_view name) const override {
        return of_->may_have(file, name);
    }

    bool sets_autoload(resolve::FileId file) const override { return of_->sets_autoload(file); }

    bool provides(resolve::FileId file) const override { return of_->provides(file); }

    bool joins_eagerly(resolve::FileId file) const override { return of_->joins_eagerly(file); }

    void add_named(std::string_view name, std::vector<Def>& out) const override {
        of_->add_named(name, out);
    }

    void add_qualified(std::string_view name, std::vector<Def>& out) const override {
        of_->add_qualified(name, out);
    }

    void add_consulting(std::string_view name, std::vector<resolve::FileId>& out) const override {
        of_->add_consulting(name, out);
    }

    void add_waiting(std::string_view stem, std::vector<resolve::FileId>& out) const override {
        of_->add_waiting(stem, out);
    }

    void add_importers(resolve::FileId file, std::vector<resolve::FileId>& out) const override {
        of_->add_importers(file, out);
    }

    bool knows(std::string_view name) const override { return of_->knows(name); }

    graph::GraphId node_end() const override { return of_->node_end(); }

    std::size_t node_count() const override { return of_->node_count(); }

    std::size_t edge_count() const override { return of_->edge_count(); }

    std::vector<graph::GraphId> nodes(resolve::FileId file) const override {
        return of_->nodes(file);
    }

    graph::GraphId node(resolve::SymRef ref) const override { return of_->node(ref); }

    std::optional<resolve::SymRef> symbol_of(graph::GraphId node) const override {
        return of_->symbol_of(node);
    }

    graph::NodeKind kind(graph::GraphId node) const override { return of_->kind(node); }

    void add_edges(graph::GraphId node, std::vector<graph::EdgeEnds>& out) const override {
        of_->add_edges(node, out);
    }

private:
    std::shared_ptr<const graph::SavedGraph> of_;
    mutable std::set<resolve::FileId> read_;
};

/// `files`, settled and saved, and a graph over that.
struct Opened {
    explicit Opened(const Files& files) {
        graph::CodeGraph first(parse::LanguageRegistry::builtin());
        test::load(first, files, extracted);
        saved = std::make_shared<const Watched>(
            std::make_shared<const test::SavedProject>(first, files, extracted));
        nodes = first.sink().node_count();
        edges = first.sink().edge_count();
        graph.attach(saved);
    }

    std::set<std::string> read_by(const std::string& path, const std::string& text) {
        test::feed(graph, path, text, extracted);
        graph.settle();
        return saved->read();
    }

    test::ExtractedFiles extracted;
    std::shared_ptr<const Watched> saved;
    graph::CodeGraph graph{parse::LanguageRegistry::builtin()};
    std::size_t nodes = 0;
    std::size_t edges = 0;
};

/// 60 TypeScript modules, each calling the next one's function; scripts and data beside them.
Files modules() {
    Files files;
    for (int i = 0; i < 60; ++i) {
        const std::string n = std::to_string(i);
        const std::string next = std::to_string((i + 1) % 60);
        files["src/m" + n + ".ts"] = "import { run" + next + " } from './m" + next +
                                     "';\nexport function run" + n + "() {\n  run" + next +
                                     "();\n}\n";
        files["scripts/s" + n + ".py"] =
            "class Job" + n + ":\n    def go(self):\n        " + "self.done" + n + " = 1\n";
        files["data/d" + n + ".json"] = "{\"key" + n + "\": 1}\n";
    }
    return files;
}

TEST(SavedFiles, NothingIsReadBeforeAChange) {
    Opened opened(modules());
    EXPECT_TRUE(opened.saved->read().empty());
    EXPECT_EQ(opened.graph.sink().node_count(), opened.nodes);
    EXPECT_EQ(opened.graph.sink().edge_count(), opened.edges);
}

TEST(SavedFiles, AChangeReadsItsFileAndWhoeverAskedForWhatItDefines) {
    Opened body(modules());
    // Its own calls lead to the module it imports; nobody else hears of them.
    EXPECT_EQ(body.read_by("src/m7.ts", "import { run8 } from './m8';\nexport function run7() {\n"
                                        "  run8();\n  run8();\n}\n"),
              (std::set<std::string>{"src/m7.ts", "src/m8.ts"}));
    Opened renamed(modules());
    EXPECT_EQ(renamed.read_by("src/m7.ts", "import { run8 } from './m8';\n"
                                           "export function gone7() {\n  run8();\n}\n"),
              (std::set<std::string>{"src/m6.ts", "src/m7.ts", "src/m8.ts"}));
}

TEST(SavedFiles, ANewFileReadsNoOther) {
    Opened opened(modules());
    EXPECT_TRUE(
        opened.read_by("src/new.ts", "export function brandNew() {\n  return 1;\n}\n").empty());
    EXPECT_EQ(opened.graph.sink().node_count(), opened.nodes + 2);
}

// `import { join } from 'node:path'` in one file is no news to the thousands that call a `join`.
TEST(SavedFiles, AnImportOnlyBodiesUseReadsNoOtherFile) {
    auto files = modules();
    for (int i = 0; i < 40; ++i) {
        files["src/uses" + std::to_string(i) + ".ts"] =
            "import { join } from 'node:path';\njoin('a', 'b');\n";
    }
    const std::string text = "import { join } from 'node:path';\n"
                             "export function brandNew() {\n  return join('a');\n}\n";
    EXPECT_TRUE(Opened(files).read_by("src/new.ts", text).empty());
    EXPECT_EQ(Opened(files).read_by("src/m7.ts", files["src/m7.ts"] + text),
              (std::set<std::string>{"src/m7.ts", "src/m8.ts"}));
}

TEST(SavedFiles, AWriteOfAMemberReadsThoseThatMayHaveIt) {
    Opened opened(modules());
    const auto read = opened.read_by("scripts/s3.py", "class Job3:\n    def go(self):\n"
                                                      "        self.done9 = 1\n");
    EXPECT_TRUE(read.contains("scripts/s3.py"));
    EXPECT_LE(read.size(), 4U);
}

/// 40 classes that an application loads and as many tests of them, by the names of files.
Files framework() {
    Files files{{"config/application.rb",
                 "module Shop\n  class Application\n    config.autoload_paths << "
                 "'extras'\n  end\nend\n"},
                {"py/conftest.py", "import pytest\n\n@pytest.fixture\ndef till():\n    return 1\n"},
                {"py/far.py", "import pytest\n\n@pytest.fixture\ndef drawer():\n    return 1\n"}};
    for (int i = 0; i < 40; ++i) {
        const std::string n = std::to_string(i);
        files["extras/shelf" + n + ".rb"] = "class Shelf" + n + "\nend\n";
        files["spec/shelf" + n + "_spec.rb"] =
            "describe 'it' do\n  let(:shelf) { Shelf" + n + ".new }\nend\n";
        files["py/test_" + n + ".py"] = "def test_" + n + "(till):\n    assert till\n";
    }
    return files;
}

// Where constants are loaded from any file may say: those that do are read at the start.
TEST(SavedFiles, WhatSetsTheAutoloaderIsReadAtTheStartAndNoOther) {
    Opened opened(framework());
    EXPECT_EQ(opened.saved->read(), (std::set<std::string>{"config/application.rb"}));
}

TEST(SavedFiles, AMethodOfAnExampleGroupIsNewsToNoOtherFile) {
    Opened opened(framework());
    EXPECT_EQ(opened.read_by("spec/shelf7_spec.rb",
                             "describe 'it' do\n  let(:shelf) { Shelf7.new }\n"
                             "  let(:other) { shelf }\nend\n"),
              (std::set<std::string>{"config/application.rb", "extras/shelf7.rb",
                                     "spec/shelf7_spec.rb"}));
}

// What a test is handed no import says: the files that hand something on, all of them at once.
TEST(SavedFiles, ATestReadsTheFilesThatProvideAndNoOtherTest) {
    Opened opened(framework());
    EXPECT_EQ(opened.read_by("py/test_7.py", "def test_7(till):\n    till.shut()\n"),
              (std::set<std::string>{"config/application.rb", "py/conftest.py", "py/far.py",
                                     "py/test_7.py"}));
}

// What a module calls on itself, and where a `super` leads, the classes say that have it for a
// base: no name in the file that changes leads to them.
TEST(SavedFiles, WhoInheritsAClassIsFoundByTheWordsOfAFile) {
    const Files before{
        {"walk.rb", "module Walk\n  def go\n  end\nend\n"},
        {"dog.rb", "class Dog\n  include Walk\n  def step\n  end\nend\n"},
        {"car.rb", "class Car\n  def step\n  end\nend\n"},
        {"lid.py", "class Lid:\n    def shut(self): ...\n"},
        {"box.py", "from top import Top\nfrom lid import Lid\n\nclass Box(Top, Lid): ...\n"},
        {"top.py", "class Top:\n    def shut(self): ...\n"}};
    for (const auto& [path, text] :
         Files{{"walk.rb", "module Walk\n  def go\n    step\n  end\nend\n"},
               {"top.py", "class Top:\n    def shut(self):\n        super().shut()\n"}}) {
        Opened opened(before);
        opened.read_by(path, text);
        auto files = before;
        files[path] = text;
        std::set<std::string> unlabelled;
        for (const auto& [other, unused] : before) {
            unlabelled.insert(other);
        }
        EXPECT_EQ(test::differs(opened.graph, files, unlabelled, opened.extracted), "") << path;
    }
}

TEST(SavedFiles, QuotedDefinitionsStayInTheirDocumentAcrossRestore) {
    const std::string fence = "```kotlin\nfun String.decorated() {}\nfun helper() {}\n";
    Files files{{"example.md", fence + "fun demo() {}\n```\n"},
                {"elsewhere.kt", "fun outside(s: String) { s.decorated(); helper() }\n"},
                {"untouched.py", "def untouched(): ...\n"}};
    auto facts = test::extract("markdown", files.at("example.md"));
    const auto extension = test::find_def(facts, "decorated");
    ASSERT_NE(extension, extract::kNone);
    ASSERT_NE(facts.defs.modifiers[extension] & extract::modifier::receiver, 0U);
    EXPECT_FALSE(resolve::joins_eagerly(facts));
    resolve::reduce_to_surface(facts);
    EXPECT_FALSE(resolve::joins_eagerly(facts));
    Opened opened(files);
    EXPECT_FALSE(opened.saved->read().contains("example.md"));
    files["example.md"] = fence + "fun demo() { helper() }\n```\n";
    const auto before = opened.graph.resolver().files_resolved();
    EXPECT_FALSE(opened.read_by("example.md", files.at("example.md")).contains("untouched.py"));
    EXPECT_EQ(opened.graph.resolver().files_resolved() - before, 1U);
    const auto answers = test::answers(opened.graph, files, {"elsewhere.kt", "untouched.py"});
    EXPECT_TRUE(std::ranges::any_of(answers.edges, [](const auto& edge) {
        return edge.from.path == "example.md" && edge.to.path == "example.md" &&
               edge.to.name == "helper";
    }));
    EXPECT_FALSE(std::ranges::any_of(answers.edges, [](const auto& edge) {
        return edge.from.path != "example.md" && edge.to.path == "example.md";
    }));
    EXPECT_EQ(
        test::differs(opened.graph, files, {"elsewhere.kt", "untouched.py"}, opened.extracted), "");
}

TEST(SavedFiles, ReboundRubyMethodsDoNotRequireAnEagerJoin) {
    const std::string path = "rebound.rb";
    const std::string body = "object.instance_eval do\n  def rebound; end\nend\n";
    const auto facts = test::extract("ruby", body);
    const auto row = test::find_def(facts, "rebound");
    ASSERT_NE(row, extract::kNone);
    ASSERT_NE(facts.defs.modifiers[row] & extract::modifier::receiver, 0U);
    EXPECT_FALSE(resolve::joins_eagerly(facts));
    Files files{{path, body}, {"unrelated.py", "def unrelated(): ...\n"}};
    Opened opened(files);
    EXPECT_TRUE(opened.saved->read().empty());
    files[path] = body + "def another; end\n";
    EXPECT_EQ(opened.read_by(path, files.at(path)), (std::set<std::string>{path}));
    EXPECT_EQ(opened.graph.resolver().files_resolved(), 1U);
    EXPECT_EQ(test::differs(opened.graph, files, {"unrelated.py"}, opened.extracted), "");
}

TEST(SavedFiles, WorkspaceContributorsJoinBeforeAnUnrelatedBodyIsRead) {
    const std::string path = "App.cs";
    const std::string app = "using Shop;\nnamespace App { class A { void Run(Store s) { ";
    Files files{{path, app + "} } }\n"},
                {"Store.cs", "namespace Shop { public class Store {} }\n"},
                {"Package.kt", "package shop\nclass Item\n"},
                {"Extensions.cs", "using Shop;\nnamespace Ext { public static class Extensions {\n"
                                  "public static void Shout(this Store s) {} } }\n"},
                {"GlobalUsings.cs", "global using Ext;\n"},
                {"unrelated.py", "def unrelated(): ...\n"}};
    Opened opened(files);
    EXPECT_EQ(opened.saved->read(),
              (std::set<std::string>{"Extensions.cs", "GlobalUsings.cs", "Package.kt"}));
    files[path] = app + "s.Shout(); } } }\n";
    EXPECT_FALSE(opened.read_by(path, files.at(path)).contains("unrelated.py"));
    EXPECT_EQ(opened.graph.resolver().files_resolved(), 1U);
    const std::set<std::string> unlabelled{"Extensions.cs", "GlobalUsings.cs", "Package.kt",
                                           "Store.cs", "unrelated.py"};
    const auto answers = test::answers(opened.graph, files, unlabelled);
    EXPECT_TRUE(std::ranges::any_of(answers.edges, [&](const auto& edge) {
        return edge.from.path == path && edge.to.path == "Extensions.cs" &&
               edge.kind == "calls_candidate";
    }));
    EXPECT_EQ(test::differs(opened.graph, files, unlabelled, opened.extracted), "");
}

/// Says of no file that it has a part in what no name of it leads to.
class Silent final : public test::SavedProject {
public:
    using SavedProject::SavedProject;

    bool sets_autoload(FileId /*file*/) const override { return false; }

    bool provides(FileId /*file*/) const override { return false; }

    bool joins_eagerly(FileId /*file*/) const override { return false; }
};

// A cache that forgot it would have the change answered without that file.
TEST(SavedFiles, AreRefusedWhenTheySayLessThanTheirFactsDo) {
    for (const auto& [path, text] :
         Files{{"config/application.rb", "config.autoload_paths << 'other'\n"},
               {"py/conftest.py", "import pytest\n"}}) {
        const auto files = framework();
        test::ExtractedFiles extracted;
        graph::CodeGraph first(parse::LanguageRegistry::builtin());
        test::load(first, files, extracted);
        graph::CodeGraph graph(parse::LanguageRegistry::builtin());
        graph.attach(std::make_shared<const Silent>(first, files, extracted));
        EXPECT_THROW(test::feed(graph, path, text, extracted);
                     graph.settle(), ulsp::core::InvariantError)
            << path;
    }
}

TEST(SavedFiles, MissingJoinSummaryIsRefusedWhenTheFileIsRead) {
    const Files files{{"GlobalUsings.cs", "global using Ext;\n"}};
    test::ExtractedFiles extracted;
    graph::CodeGraph first(parse::LanguageRegistry::builtin());
    test::load(first, files, extracted);
    graph::CodeGraph graph(parse::LanguageRegistry::builtin());
    graph.attach(std::make_shared<const Silent>(first, files, extracted));
    EXPECT_THROW(test::feed(graph, "GlobalUsings.cs", "global using Other;\n", extracted),
                 ulsp::core::InvariantError);
}

// Attached to twice, or after files were given, ids would mean two files each.
TEST(SavedFiles, AreTakenByAnEmptyGraphAlone) {
    Opened opened(modules());
    EXPECT_THROW(opened.graph.attach(opened.saved), ulsp::core::InvariantError);
    graph::CodeGraph given(parse::LanguageRegistry::builtin());
    test::feed(given, "a.ts", "export const a = 1;\n");
    EXPECT_THROW(given.attach(opened.saved), ulsp::core::InvariantError);
    graph::CodeGraph empty(parse::LanguageRegistry::builtin());
    EXPECT_THROW(empty.attach(nullptr), ulsp::core::InvariantError);
}

} // namespace
