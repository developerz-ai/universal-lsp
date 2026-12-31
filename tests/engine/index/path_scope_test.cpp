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

// The disk reads a path to its zero byte, and no file with a control character in its name is
// indexed: whoever is asked for one is asked for another file than the answer would say.
TEST(EnginePathScope, NoFileIsAskedForWithAControlCharacter) {
    const fs::path root = fs::temp_directory_path() / "repo";
    using namespace std::string_literals;
    for (const auto& given : {"src/a.sh\0.ts"s, "\0"s, "src/a\nb"s, "\x1b[2J"s, "a\x7f"s,
                              "src/\xc2\x9b"s, (root / "a").string() + "\0"s}) {
        EXPECT_EQ(indexer::path_below(root, given), std::nullopt);
        EXPECT_EQ(indexer::why_not_below(given),
                  "has a control character in it, which no path of an index has");
        EXPECT_THROW(PathScope(root, {given}), indexer::PathScopeError);
    }
    EXPECT_EQ(indexer::path_below(root, "src/\xc3\xa9.ts"), "src/\xc3\xa9.ts");
    EXPECT_EQ(indexer::why_not_below("../a.ts"), "lies outside the workspace");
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
