// How a path a caller gives is read (index/path_scope.hpp): one spelling for one place,
// whole names only, and never a silent "nothing there".
#include "engine/index/path_scope.hpp"
#include "index_fixture.hpp"

namespace ulsp::test {
namespace {

using indexer::PathScope;

TEST(EnginePathScope, OnePlaceHasOneSpelling) {
    const fs::path root = fs::temp_directory_path() / "repo";
    for (const std::string given : {"src", "src/", "./src", "./src/", "src/.", "lib/../src"}) {
        EXPECT_EQ(indexer::path_below(root, given), "src") << given;
    }
    EXPECT_EQ(indexer::path_below(root, (root / "src/a.py").string()), "src/a.py");
    for (const std::string given : {"", ".", "./", "src/.."}) {
        EXPECT_EQ(indexer::path_below(root, given), "") << given;
    }
    EXPECT_EQ(indexer::path_below(root, root.string()), "");
    for (const std::string given : {"..", "../src", "src/../../x", "/"}) {
        EXPECT_EQ(indexer::path_below(root, given), std::nullopt) << given;
    }
    EXPECT_EQ(indexer::path_below(root, root.string() + "-old/a.py"), std::nullopt);
}

TEST(EnginePathScope, ADirectoryHoldsWhatIsInItAndNotWhatIsCalledAlike) {
    const PathScope scope({}, {"./src/", "tools/run.py"});
    EXPECT_TRUE(scope.covers("src/a.py"));
    EXPECT_TRUE(scope.covers("src/deep/b.py"));
    EXPECT_TRUE(scope.covers("tools/run.py"));
    EXPECT_FALSE(scope.covers("srcfoo/a.py"));
    EXPECT_FALSE(scope.covers("src.py"));
    EXPECT_FALSE(scope.covers("tools/run.pyi"));
    EXPECT_TRUE(PathScope({}, {}).covers("anything"));
    EXPECT_TRUE(PathScope({}, {"."}).covers("anything"));
    EXPECT_THROW(PathScope({}, {"src", "../other"}), indexer::PathScopeError);
}

class PathScopeOfAnIndex : public IndexFixture {};

TEST_F(PathScopeOfAnIndex, APathWithNoIndexedFileIsAnError) {
    const auto index = open();
    const auto snap = index->settle().snapshot;
    const auto require = [&](const std::string& path) {
        PathScope(repo(), {"pkg", path}).require_files(*snap);
    };
    EXPECT_NO_THROW(require("src/config.ts"));
    EXPECT_NO_THROW(require("./src/"));
    EXPECT_NO_THROW(require("."));
    for (const std::string path : {"sr", "src/conf", "nope/"}) {
        EXPECT_THROW(require(path), indexer::PathScopeError) << path;
    }
}

} // namespace
} // namespace ulsp::test
