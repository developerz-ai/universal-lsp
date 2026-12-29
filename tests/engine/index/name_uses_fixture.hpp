// A workspace of the files a test writes, and the uses of a name the index lists there and
// the text adds.
#ifndef ULSP_TESTS_ENGINE_INDEX_NAME_USES_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_INDEX_NAME_USES_FIXTURE_HPP

#include "engine/index/name_uses.hpp"
#include "engine/index/reference_sites.hpp"
#include "engine/index/scan_progress.hpp"
#include "index_fixture.hpp"

#include <cstddef>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {

using Files = std::vector<std::pair<std::string, std::string>>;

class NameUses : public IndexFixture {
protected:
    /// What load() asks: a suite that saves files afterwards has one that hears of it.
    virtual std::unique_ptr<indexer::WorkspaceIndex> index_to_ask() { return open(); }

    void load(const Files& files) {
        fs::remove_all(repo());
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        clock_.pass(std::chrono::hours{1});
        index_ = index_to_ask();
        snap_ = index_->settle().snapshot;
    }

    std::uint32_t node(const std::string& spec) const {
        const auto rows = indexer::resolve_symbol(*snap_, spec);
        EXPECT_FALSE(rows.empty()) << spec;
        return rows.empty() ? 0 : snap_->row_node(rows.front());
    }

    std::string at(std::uint32_t file, std::uint32_t line) const {
        return snap_->files()[file]->path + ":" + std::to_string(line + 1);
    }

    std::set<std::string> listed(const std::string& spec) const {
        std::set<std::string> out;
        for (const auto& site : indexer::settled_sites(*snap_, node(spec), {.root = repo()})) {
            out.insert(at(site.file, site.line));
        }
        return out;
    }

    /// Asked twice: of every file, and of those the index says may have the name.
    indexer::NameUses scan(const std::string& spec, std::size_t limit = 50) const {
        indexer::NameScan scan{.root = repo(), .limit = limit, .again = true};
        const auto all = indexer::unexplained_uses(*snap_, node(spec), scan);
        scan.indexed_words = true;
        const auto known = indexer::unexplained_uses(*snap_, node(spec), scan);
        EXPECT_EQ(known.unexplained, all.unexplained) << spec;
        EXPECT_EQ(known.along, all.along) << spec;
        EXPECT_EQ(known.again, all.again) << spec;
        EXPECT_EQ(known.aliases, all.aliases) << spec;
        EXPECT_EQ(known.quoted, all.quoted) << spec;
        return all;
    }

    /// How many files a scan for `spec` opens: each that it judges it has opened.
    std::size_t opened_for(const std::string& spec, indexer::NameScan scan) const {
        indexer::ScanProgress progress;
        scan.progress = &progress;
        EXPECT_TRUE(indexer::unexplained_uses(*snap_, node(spec), scan).complete);
        return progress.files();
    }

    std::set<std::string> unexplained(const std::string& spec) const {
        std::set<std::string> out;
        for (const auto& use : scan(spec).unexplained) {
            out.insert(at(use.file, use.line));
        }
        return out;
    }

    /// The imports that are proven to take it, where no edge says so.
    std::set<std::string> taken(const std::string& spec) const {
        std::set<std::string> out;
        for (const auto& use : scan(spec).taken) {
            out.insert(at(use.file, use.line));
        }
        return out;
    }

    /// Every place of its name that the answer about `spec` tells of, in whichever list: one that
    /// moves from one of them to another is not lost.
    std::set<std::string> found(const std::string& spec) const {
        auto out = listed(spec);
        out.merge(taken(spec));
        out.merge(unexplained(spec));
        return out;
    }

    /// The same, and what overrides it or it overrides.
    std::set<std::string> told(const std::string& spec) const {
        auto out = found(spec);
        const auto& graph = snap_->graph();
        for (const auto& edges : {graph.in(node(spec)), graph.out(node(spec))}) {
            for (const auto& e : edges) {
                const auto& other = graph.ref(e.node);
                if (e.kind == analysis::graph::EdgeKind::overrides) {
                    out.insert(at(other.file, snap_->symbols().start_line[other.row]));
                }
            }
        }
        return out;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_INDEX_NAME_USES_FIXTURE_HPP
