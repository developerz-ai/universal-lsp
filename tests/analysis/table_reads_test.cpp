// The guard on what a rule asks of the workspace's names and does not note
// (resolve/table_reads.hpp).
#include "engine/core/error.hpp"
#include "resolve/table_reads.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <utility>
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
    // Nobody tells of a definition by what is around it, nor by a part of that and its name.
    for (const std::string_view part : {"Shop::Till", "Till.open", "Till"}) {
        read(1, "Shop::Till.open");
        EXPECT_THROW(check(1, {names_.intern(part)}), core::InvariantError) << part;
    }
}

TEST_F(TableReadsTest, ANameThatHoldsWhatSeparatesNamesIsOnePart) {
    for (const auto& [whole, name] : {std::pair<std::string_view, std::string_view>{"Row./", "/"},
                                      {"Row.::", "::"},
                                      {"Shop.Row.operator /", "operator /"},
                                      {"Row::r#match", "r#match"},
                                      {"Row.x\\u0078", "x\\u0078"},
                                      {"Row.x\\u{78}y", "x\\u{78}y"},
                                      {"Shop\\util", "util"},
                                      {"Row..", "."}}) {
        read(1, whole);
        EXPECT_NO_THROW(check(1, {names_.intern(name)})) << whole;
    }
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
