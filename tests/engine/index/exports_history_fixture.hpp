#ifndef ULSP_TEST_EXPORTS_HISTORY_FIXTURE_HPP
#define ULSP_TEST_EXPORTS_HISTORY_FIXTURE_HPP

#include "index_fixture.hpp"

namespace ulsp::test {

class ExportsHistory : public IndexFixture {
protected:
    void SetUp() override {
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    std::string handle(std::string_view name) const {
        const auto rows = indexer::resolve_symbol(*snap_, name);
        EXPECT_EQ(rows.size(), 1U) << name;
        return indexer::symbol_handle(*snap_, rows.front());
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

} // namespace ulsp::test

#endif // ULSP_TEST_EXPORTS_HISTORY_FIXTURE_HPP
