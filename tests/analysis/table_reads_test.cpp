// The guard on what a rule asks of the workspace's names and does not note
// (resolve/table_reads.hpp).
#include "engine/core/error.hpp"
#include "resolve/table_reads.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

class TableReadsTest : public testing::Test {
protected:
    void SetUp() override {
        if (!TableReads::on) {
            GTEST_SKIP() << "a release build notes nothing";
        }
    }

    void read(FileId file, std::string_view name) {
        const TableReads::For noted(reads_, file);
        reads_.note(names_.intern(name), "by_name");
    }

    void check(FileId file, std::vector<Sid> consulted) {
        reads_.check(file, "till.rb", consulted, names_);
    }

    StringPool names_;
    TableReads reads_;
};

TEST_F(TableReadsTest, ANameThatWasReadAndNotAskedForThrows) {
    const auto open = names_.intern("open");
    read(1, "open");
    read(1, "close"); // once more for the file: as its references are, after its imports
    try {
        check(1, {open});
        FAIL() << "nobody would tell the file of a `close` that comes";
    } catch (const core::InvariantError& e) {
        EXPECT_NE(e.problem().find("'till.rb' looked 'close' up in by_name"), std::string::npos)
            << e.problem();
    }
}

TEST_F(TableReadsTest, AWholeNameIsAskedForByItsLastPart) {
    const auto open = names_.intern("open");
    read(1, "Shop::Till.open");
    EXPECT_NO_THROW(check(1, {open}));
    read(1, "Shop::Till.open");
    const auto till = names_.intern("Shop::Till");
    EXPECT_THROW(check(1, {till}), core::InvariantError);
}

TEST_F(TableReadsTest, WhatAnotherFileReadOrNobodyIsNoneOfIts) {
    read(2, "close");
    // Between two files: who is told of a change is looked up.
    reads_.note(names_.intern("add"), "by_name");
    EXPECT_NO_THROW(check(1, {}));
    reads_.drop(2);
    EXPECT_NO_THROW(check(2, {}));
}

} // namespace
} // namespace ulsp::analysis::resolve
