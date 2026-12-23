// A workspace of the files a test writes, and the uses of a name the index lists there and
// the text adds.
#ifndef ULSP_TESTS_ENGINE_INDEX_NAME_USES_FIXTURE_HPP
#define ULSP_TESTS_ENGINE_INDEX_NAME_USES_FIXTURE_HPP

#include "engine/index/name_uses.hpp"
#include "engine/index/reference_sites.hpp"
#include "index_fixture.hpp"

#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {

using Files = std::vector<std::pair<std::string, std::string>>;

class NameUses : public IndexFixture {
protected:
    void load(const Files& files) {
        fs::remove_all(repo());
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        index_ = open();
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

    indexer::NameUses scan(const std::string& spec, std::size_t limit = 50) const {
        return indexer::unexplained_uses(*snap_, node(spec),
                                         {.root = repo(), .limit = limit, .again = true});
    }

    std::set<std::string> unexplained(const std::string& spec) const {
        std::set<std::string> out;
        for (const auto& use : scan(spec).unexplained) {
            out.insert(at(use.file, use.line));
        }
        return out;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_INDEX_NAME_USES_FIXTURE_HPP
