// Who asks of many symbols reads each file once (index/file_refs.hpp), and has to hear of each
// what somebody hears who asks of it alone: so of every symbol of the fixtures of every language,
// and of those that code uses by another name than their own.
#include "engine/index/callers.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/file_refs.hpp"
#include "index_fixture.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using Sites = std::vector<indexer::ReferenceSite>;

std::string said(const Sites& sites) {
    std::string out;
    for (const auto& s : sites) {
        out += std::to_string(s.file) + ":" + std::to_string(s.begin) + "-" +
               std::to_string(s.end) + (s.certain ? " certain" : "") + (s.import ? " import" : "") +
               (s.shared ? " shared" : "") + (s.reads ? " reads" : "") + " by " +
               std::to_string(s.source) + " as '" + s.as + "'\n";
    }
    return out;
}

class FileRefsTest : public IndexFixture {
protected:
    /// The workspace as it is on disk. Once a test: a second index begins with what the first one
    /// left, and settles without a file in its report.
    indexer::SnapshotPtr indexed() {
        index_ = open();
        return index_->settle().snapshot;
    }

    /// How many places all symbols of the workspace are used at, each asked for both ways.
    static std::size_t places(const indexer::SnapshotPtr& snap) {
        indexer::FileRefs read(*snap);
        std::size_t out = 0;
        const auto& graph = snap->graph();
        for (std::uint32_t row = 0; row < snap->symbols().size(); ++row) {
            if (!snap->symbols().live(row)) {
                continue;
            }
            const auto node = snap->row_node(row);
            const auto same = [&](const std::string& what, const Sites& alone,
                                  const Sites& together) {
                EXPECT_EQ(said(together), said(alone))
                    << what << " of " << snap->symbols().qualified_name(row);
                out += alone.size();
            };
            same("uses", indexer::reference_sites(*snap, node),
                 indexer::reference_sites(*snap, node, {}, &read));
            same("instances", indexer::construction_sites(*snap, node),
                 indexer::construction_sites(*snap, node, &read));
            same("other names", indexer::alias_sites(*snap, node),
                 indexer::alias_sites(*snap, node, &read));
            const auto its = graph.entity(node);
            const std::vector<std::uint32_t> used(its.begin(), its.end());
            const auto name = snap->symbols().name(row);
            for (const auto& edge : graph.entity_in(node)) {
                same("uses by one",
                     indexer::sites_between(*snap, edge.node, used, name, indexer::proof_of(edge)),
                     indexer::sites_between(*snap, edge.node, used, name, indexer::proof_of(edge),
                                            {}, &read));
            }
        }
        return out;
    }

private:
    std::unique_ptr<indexer::WorkspaceIndex> index_;
};

class FileRefsOf : public FileRefsTest, public testing::WithParamInterface<const char*> {};

TEST_P(FileRefsOf, EachSymbolIsUsedWhereItIsWhenAskedAlone) {
    fs::remove_all(repo());
    copy_tree(fs::path(ULSP_ANALYSIS_FIXTURES) / GetParam() / "resolve", repo());
    EXPECT_GT(places(indexed()), 0U);
}

INSTANTIATE_TEST_SUITE_P(Languages, FileRefsOf,
                         testing::Values("c", "cpp", "csharp", "elixir", "go", "java", "javascript",
                                         "kotlin", "lua", "php", "python", "ruby", "rust", "swift",
                                         "typescript"),
                         [](const auto& run) { return std::string(run.param); });

// By the name of an import, of a barrel's import and of an accessor, by none, and as a setter.
TEST_F(FileRefsTest, WhatIsUsedByAnotherNameIsFoundTogetherToo) {
    fs::remove_all(repo());
    spit(repo() / "ts/till.ts", "export function open() { return 1; }\n"
                                "export class Till { constructor(n: number) {} }\n"
                                "export class Low extends Till { constructor() { super(1); } }\n");
    spit(repo() / "ts/index.ts",
         "export { open as start } from './till';\nexport * from './till';\n");
    spit(repo() / "ts/use.tsx",
         "import { start as begin, Till as Box, open } from './index';\n"
         "export function run() { begin(); open(); return new Box(1); }\nbegin();\n");
    spit(repo() / "py/till.py", "def open_till():\n    return 1\n");
    spit(repo() / "py/use.py", "from py.till import open_till as start\n\n\ndef run():\n"
                               "    return start()\n\n\nstart()\n");
    spit(repo() / "rb/till.rb", "class Till\n  def total=(sum)\n    @sum = sum\n  end\n\n"
                                "  def total\n    @sum\n  end\n\n  def reset\n"
                                "    self.total = 1\n    total\n  end\nend\n");
    spit(repo() / "jvm/Cart.kt", "package jvm\nclass Cart(val size: Int)\n"
                                 "fun run(u: User) = u.name\n");
    spit(repo() / "jvm/User.java",
         "package jvm;\nclass User {\n  String getName() { return \"\"; }\n"
         "  int of(Cart cart) { return cart.getSize(); }\n}\n");
    const auto snap = indexed();
    EXPECT_GT(places(snap), 0U);
    indexer::FileRefs read(*snap);
    const auto alias = [&](const char* spec) {
        const auto rows = indexer::resolve_symbol(*snap, spec);
        EXPECT_FALSE(rows.empty()) << spec;
        return rows.empty()
                   ? 0U
                   : indexer::alias_sites(*snap, snap->row_node(rows.front()), &read).size();
    };
    EXPECT_EQ(alias("ts/till.ts:open"), 2U); // begin(), twice
    EXPECT_EQ(alias("open_till"), 2U);
    EXPECT_EQ(alias("User.getName"), 1U);
    EXPECT_EQ(alias("Cart.size"), 1U);
}

} // namespace
} // namespace ulsp::test
