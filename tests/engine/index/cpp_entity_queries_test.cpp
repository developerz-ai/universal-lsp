// A C++ function declared in a header and defined in a source file is one
// symbol to every query: asked at either end, each caller is there once.
#include "engine/index/architecture.hpp"
#include "engine/index/explore_rank.hpp"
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

class CppEntityQueriesSpecialCallables : public IndexFixture {
protected:
    void SetUp() override {
        spit(repo() / "till.cpp", source_);
        spit(repo() / "not_till.cpp",
             "struct OtherTill { int operator[](int i) { return i; } };\n");
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    std::string_view spelling(indexer::Row row) const {
        const auto& facts = snap_->files()[snap_->row_file(row)]->extracted->facts();
        const auto span = facts.defs.name_range[snap_->row_def(row)].bytes;
        return std::string_view(source_).substr(span.begin, span.end - span.begin);
    }

    const std::string source_ = R"cpp(int shut() { return 0; }
int look() { return 1; }
struct Till {
    ~Till() { shut(); }
    int operator[](int) const { return look(); }
    explicit operator bool () const { return true; }
    bool operator ==(int) const;
    bool operator==(double) const { return false; }
};
bool Till::operator==(int) const { return true; }
namespace shop { struct Other { ~Other(); operator const Till*() const &; }; }
shop::Other::~Other() {}
shop::Other::operator const Till* /* trivia */ () const & { return nullptr; }
namespace shop {
struct Friend {
    friend bool operator<(Friend, Friend);
    friend bool operator>(Friend, Friend) { return false; }
};
}
)cpp";
    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

TEST_F(CppEntityQueriesSpecialCallables, SearchAndExploreNameExactMethods) {
    for (const auto name : {"Till::~Till", "Till::operator[]", "Till::operator bool",
                            "shop::Other::~Other", "shop::Other::operator const Till*"}) {
        SCOPED_TRACE(name);
        const auto& symbols = snap_->symbols();
        const auto matches = [&](indexer::Row row) {
            return symbols.qualified_name(row) == name &&
                   symbols.kind[row] == analysis::graph::NodeKind::method;
        };
        const auto hits = indexer::search(*snap_, name, 10);
        EXPECT_TRUE(std::ranges::all_of(hits, [&](const auto& h) { return matches(h.row); }));
        const auto hit = std::ranges::find_if(hits, [&](const auto& h) { return matches(h.row); });
        ASSERT_NE(hit, hits.end());
        EXPECT_EQ(spelling(hit->row), symbols.name(hit->row));
        const auto ranked = indexer::rank_for_explore(*snap_, name, 10);
        EXPECT_TRUE(std::ranges::any_of(ranked.symbols,
                                        [&](const auto& h) { return h.named && matches(h.row); }));
    }
}

TEST_F(CppEntityQueriesSpecialCallables, ImpactStartsAtTheCallableNotItsClass) {
    for (const auto& [callee, caller] :
         {std::pair{"shut", "Till::~Till"}, std::pair{"look", "Till::operator[]"}}) {
        const auto rows = indexer::resolve_symbol(*snap_, callee);
        ASSERT_EQ(rows.size(), 1U);
        const auto im = indexer::impact(*snap_, {snap_->row_node(rows.front())}, 1, false);
        ASSERT_EQ(im.items.size(), 1U) << callee;
        EXPECT_EQ(im.items.front().depth, 1U);
        EXPECT_EQ(indexer::view(*snap_, im.items.front().node).name, caller);
        EXPECT_EQ(im.items.front().via, EdgeKind::calls);
    }
}

TEST_F(CppEntityQueriesSpecialCallables, SearchRequiresLiteralFileOwnerAndPunctuation) {
    const auto hits = indexer::search(*snap_, "till.cpp:operator[]", 10);
    ASSERT_EQ(hits.size(), 1U);
    EXPECT_EQ(snap_->symbols().qualified_name(hits.front().row), "Till::operator[]");
    for (const auto name : {"Till::operator!=", "till.cpp:OtherTill::operator[]",
                            "missing.cpp:Till::operator[]", "::Other::~Other"}) {
        SCOPED_TRACE(name);
        EXPECT_TRUE(indexer::search(*snap_, name, 10).empty());
        EXPECT_TRUE(indexer::resolve_symbol(*snap_, name).empty());
    }
}

TEST_F(CppEntityQueriesSpecialCallables, DeclarationMatchesOnlyItsOwnEqualArityOverload) {
    const auto canonical = [&](indexer::Row row) {
        return snap_->graph().canonical(snap_->row_node(row));
    };
    const auto rows = indexer::resolve_symbol(*snap_, "Till::operator==");
    ASSERT_EQ(rows.size(), 3U);
    const auto& symbols = snap_->symbols();
    const auto declaration =
        std::ranges::find_if(rows, [&](auto row) { return spelling(row) == "operator =="; });
    ASSERT_NE(declaration, rows.end());
    for (const auto row : rows) {
        EXPECT_EQ(symbols.kind[row], analysis::graph::NodeKind::method);
        if (row != *declaration) {
            EXPECT_EQ(spelling(row), "operator==");
            if (symbols.start_line[row] > symbols.start_line[*declaration] + 1) {
                EXPECT_EQ(canonical(row), canonical(*declaration));
            } else {
                EXPECT_NE(canonical(row), canonical(*declaration));
            }
        }
    }
    EXPECT_EQ(indexer::named_symbols(*snap_, "Till::operator==").size(), 2U);
    for (const auto name : {"shop::Other::~Other", "shop::Other::operator const Till*"}) {
        const auto places = indexer::resolve_symbol(*snap_, name);
        ASSERT_EQ(places.size(), 2U) << name;
        EXPECT_EQ(canonical(places.front()), canonical(places.back())) << name;
        for (const auto row : places) {
            EXPECT_EQ(spelling(row), symbols.name(row));
        }
    }
}

TEST_F(CppEntityQueriesSpecialCallables, FriendOperatorBodyDefinesAFreeFunction) {
    EXPECT_TRUE(indexer::resolve_symbol(*snap_, "operator<").empty());
    EXPECT_TRUE(indexer::resolve_symbol(*snap_, "shop::Friend::operator>").empty());
    const auto rows = indexer::resolve_symbol(*snap_, "shop::operator>");
    ASSERT_EQ(rows.size(), 1U);
    EXPECT_EQ(snap_->symbols().qualified_name(rows.front()), "shop::operator>");
    EXPECT_EQ(snap_->symbols().kind[rows.front()], analysis::graph::NodeKind::function);
}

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
        const auto im = indexer::impact(*snap_, {node(spec)}, 3, false);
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
