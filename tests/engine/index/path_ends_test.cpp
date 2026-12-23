// Routes between symbols that are several nodes each: the overloads of a name. A route
// from any of them is one, so "no path" is said of them all.
#include "engine/index/queries.hpp"
#include "index_fixture.hpp"

#include <algorithm>

namespace ulsp::test {
namespace {

// Of `put`, the overload that ranks second is the one with a caller and a callee.
constexpr const char* kOverloads =
    "int sink(int a) {\n    return a;\n}\n\n"
    "int put(int a) {\n    return a;\n}\n\n"
    "int put(int a, int b) {\n    return sink(a + b);\n}\n\n"
    "int step(int a) {\n    return sink(a);\n}\n\n"
    "int put(int a, int b, int c) {\n    return step(a + b + c);\n}\n\n"
    "int alone(int a) {\n    return a;\n}\n";

class PathEnds : public IndexFixture {
protected:
    void SetUp() override {
        spit(repo() / "native/put.cpp", kOverloads);
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    indexer::RouteEnds ends(std::string_view spec) const {
        const auto symbols = indexer::named_symbols(*snap_, spec);
        EXPECT_EQ(symbols.size(), 1U) << spec;
        return {*snap_, symbols.at(0)};
    }

    std::vector<std::vector<std::string>> routes(std::string_view from, std::string_view to,
                                                 std::size_t k) const {
        std::vector<std::vector<std::string>> out;
        for (const auto& path :
             indexer::dependency_paths(*snap_, ends(from), ends(to), true, k, 6, nullptr).paths) {
            auto& names = out.emplace_back();
            for (const auto node : path.nodes) {
                const auto v = indexer::view(*snap_, node);
                names.push_back(v.name + ":" + std::to_string(v.line));
            }
        }
        return out;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

using Routes = std::vector<std::vector<std::string>>;

TEST_F(PathEnds, ARouteStartsAtAnyOverload) {
    ASSERT_EQ(ends("put").nodes.size(), 3U);
    const auto one = indexer::dependency_path(*snap_, ends("put"), ends("sink"), true);
    ASSERT_TRUE(one.path.has_value());
    EXPECT_EQ(one.path->edges.size(), 1U) << "the shortest of them all";
    EXPECT_EQ(indexer::view(*snap_, one.path->nodes.front()).line, 9U);
    EXPECT_EQ(routes("put", "sink", 1), (Routes{{"put:9", "sink:1"}}));
}

TEST_F(PathEnds, SeveralRoutesAreOverEveryOverload) {
    EXPECT_EQ(routes("put", "sink", 5),
              (Routes{{"put:9", "sink:1"}, {"put:17", "step:13", "sink:1"}}));
}

TEST_F(PathEnds, ARouteEndsAtAnyOverload) {
    spit(repo() / "native/caller.cpp", "int put(int a, int b);\n\n"
                                       "int caller() {\n    return put(1, 2);\n}\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto to = indexer::named_symbols(*snap_, "native/put.cpp:put");
    ASSERT_EQ(to.size(), 1U);
    const auto from = ends("caller");
    EXPECT_TRUE(indexer::dependency_path(*snap_, from, {*snap_, to[0]}, true).path.has_value());
}

TEST_F(PathEnds, NoRouteIsSaidOfThemAll) {
    const auto none = indexer::dependency_path(*snap_, ends("put"), ends("alone"), true);
    EXPECT_FALSE(none.path.has_value());
    EXPECT_TRUE(routes("put", "alone", 3).empty());
    // The first overload reaches nothing by itself.
    const auto first =
        indexer::dependency_path(*snap_, ends("put").nodes.front(), ends("sink"), true);
    EXPECT_FALSE(first.path.has_value()) << "else this test shows nothing";
}

} // namespace
} // namespace ulsp::test
