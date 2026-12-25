// What a change reads of a workspace a cache saved (resolve::Saved): the files it touches, not
// the files there are. That the answers are right all the same, random_saves_test.cpp holds.
#include "restored.hpp"

#include <gtest/gtest.h>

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
