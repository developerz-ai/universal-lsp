// A C++ function declared in a header and defined in a source file is one
// symbol to every query: asked at either end, each caller is there once.
#include "engine/index/architecture.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "engine/index/repo_map.hpp"
#include "index_fixture.hpp"

#include <algorithm>

namespace ulsp::test {
namespace {

using analysis::graph::EdgeKind;

class CppEntityQueries : public IndexFixture {
protected:
    void SetUp() override {
        spit(repo() / "eng/wheel.hpp", "#pragma once\nnamespace eng {\nint spin(int turns);\n}\n");
        spit(repo() / "eng/wheel.cpp", "#include \"wheel.hpp\"\nnamespace eng {\n"
                                       "int grease(int n) { return n; }\n"
                                       "int spin(int n) { return n == 0 ? 0 : grease(n); }\n"
                                       "int twirl() { return spin(2); }\n}\n");
        spit(repo() / "eng/car.cpp", "#include \"wheel.hpp\"\n"
                                     "int drive() { return eng::spin(1) + eng::spin(2); }\n"
                                     "int trip() { return drive(); }\n");
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    std::uint32_t node(const std::string& spec) const {
        const auto rows = indexer::resolve_symbol(*snap_, spec);
        EXPECT_EQ(rows.size(), 1U) << spec;
        return rows.empty() ? 0 : snap_->row_node(rows.front());
    }

    std::vector<std::string> names(const std::vector<indexer::Related>& related) const {
        std::vector<std::string> out;
        for (const auto& r : related) {
            out.push_back(indexer::view(*snap_, r.node).name);
        }
        std::ranges::sort(out);
        return out;
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

using Names = std::vector<std::string>;

TEST_F(CppEntityQueries, EitherEndListsEveryCallerOnce) {
    for (const char* spec : {"eng/wheel.hpp:eng::spin", "eng/wheel.cpp:eng::spin"}) {
        const auto r = indexer::relations(*snap_, node(spec), false);
        EXPECT_EQ(names(r.incoming), (Names{"drive", "eng::twirl"})) << spec;
        EXPECT_EQ(names(r.outgoing), Names{"eng::grease"}) << spec;
        EXPECT_EQ(r.uncertain_incoming, 0U) << spec;
    }
    // The callee is one too.
    EXPECT_EQ(names(indexer::relations(*snap_, node("drive"), true).outgoing), Names{"eng::spin"});
}

TEST_F(CppEntityQueries, ImpactGoesOnFromEitherEnd) {
    for (const char* spec : {"eng/wheel.hpp:eng::spin", "eng/wheel.cpp:eng::spin"}) {
        const auto im = indexer::impact(*snap_, {node(spec)}, 3, 100, false);
        Names reached;
        for (const auto& item : im.items) {
            reached.push_back(indexer::view(*snap_, item.node).name);
        }
        std::ranges::sort(reached);
        EXPECT_EQ(reached, (Names{"drive", "eng::twirl", "trip"})) << spec;
        EXPECT_EQ(im.files, (Names{"eng/car.cpp", "eng/wheel.cpp", "eng/wheel.hpp"})) << spec;
    }
}

TEST_F(CppEntityQueries, EveryEndCountsTheSameFanIn) {
    const auto counts = indexer::fan_in(*snap_);
    const auto declared = node("eng/wheel.hpp:eng::spin");
    const auto defined = node("eng/wheel.cpp:eng::spin");
    EXPECT_EQ(counts[declared], counts[defined]);
    const auto unused =
        indexer::unreferenced(*snap_, analysis::parse::LanguageRegistry::builtin(), {});
    for (const auto r : unused) {
        EXPECT_NE(snap_->row_node(r), declared);
        EXPECT_NE(snap_->row_node(r), defined);
    }
}

TEST_F(CppEntityQueries, APathRunsThroughTheDefinition) {
    const auto found = indexer::dependency_path(*snap_, node("trip"), node("eng::grease"), false);
    ASSERT_TRUE(found.path);
    EXPECT_EQ(found.path->uncertain, 0U);
}

TEST_F(CppEntityQueries, ReferenceSitesAreCertainFromEitherEnd) {
    for (const char* spec : {"eng/wheel.hpp:eng::spin", "eng/wheel.cpp:eng::spin"}) {
        const auto sites = indexer::reference_sites(*snap_, node(spec));
        EXPECT_EQ(sites.size(), 3U) << spec;
        EXPECT_TRUE(std::ranges::all_of(sites, &indexer::ReferenceSite::certain)) << spec;
    }
}

} // namespace
} // namespace ulsp::test
