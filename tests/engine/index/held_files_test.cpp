// What an index's owner knows of the files it holds, without asking the committer.
#include "engine/index/held_files.hpp"
#include "index_fixture.hpp"

#include <memory>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using HeldFilesTest = IndexFixture;

/// The record of `path` in `model`, as a commit takes it.
std::shared_ptr<indexer::FileRecord> record_of(const indexer::ReadModel& model,
                                               const std::string& path) {
    const auto index = model.file_index(path);
    return index ? std::make_shared<indexer::FileRecord>(*model.records()[*index]) : nullptr;
}

TEST_F(HeldFilesTest, FactsAreHeldAsLongAsOneFileHasThem) {
    const std::string text = "def twice():\n    pass\n";
    spit(repo() / "twin/a.py", text);
    spit(repo() / "twin/b.py", text);
    auto index = open();
    const auto both = index->settle().snapshot->shared_model();
    const auto a = record_of(*both, "twin/a.py");
    ASSERT_NE(a, nullptr);
    const auto key = a->extracted->key;

    indexer::HeldFiles held(both);
    EXPECT_TRUE(held.holds("twin/a.py"));
    EXPECT_FALSE(held.holds("twin/c.py"));
    EXPECT_EQ(held.records().size(), both->records().size());
    EXPECT_NE(held.find(key), nullptr);

    fs::remove(repo() / "twin/a.py");
    const auto one = open()->settle().snapshot->shared_model();
    held.commit(one, {}, {"twin/a.py"});
    EXPECT_FALSE(held.holds("twin/a.py"));
    EXPECT_NE(held.find(key), nullptr) << "twin/b.py has the same text";

    spit(repo() / "twin/b.py", "def other():\n    pass\n");
    const auto edited = open()->settle().snapshot->shared_model();
    const auto b = record_of(*edited, "twin/b.py");
    ASSERT_NE(b, nullptr);
    held.commit(edited, {b}, {});
    EXPECT_TRUE(held.holds("twin/b.py"));
    EXPECT_EQ(held.find(key), nullptr) << "no file has that text any more";
    EXPECT_EQ(held.find(b->extracted->key), b->extracted);

    held = {};
    EXPECT_FALSE(held.holds("twin/b.py"));
    EXPECT_EQ(held.find(b->extracted->key), nullptr);
}

} // namespace
} // namespace ulsp::test
