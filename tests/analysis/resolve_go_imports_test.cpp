// What a Go import binds when the statement gives it no name (resolve/imports_native.cpp), and
// which module of the workspace its path belongs to (resolve/go_modules.hpp).
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using graph::CodeGraph;

bool has_edge(const CodeGraph& g, const std::string& line) {
    const auto edges = g.dump_edges();
    return std::ranges::find(edges, line) != edges.end();
}

TEST(Resolve, GoMajorVersionIsNoPackageName) {
    // `v2` is the version of the module, and `.v3` gopkg.in's: the package is what stands
    // before it. A first version is written by no path, so `v1` is a name.
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g,
               {{"go.mod", "module example.com/shop/v2\n\ngo 1.21\n"},
                {"shop.go", "package shop\n\nfunc Open() {}\n"},
                {"till/v3/till.go", "package till\n\nfunc Count() {}\n"},
                {"api/v1/api.go", "package v1\n\nfunc Serve() {}\n"},
                {"other/open.go", "package other\n\nfunc Open() {}\n"},
                {"cmd/main.go", "package main\n\nimport (\n\t\"example.com/shop/v2\"\n"
                                "\t\"example.com/shop/v2/api/v1\"\n"
                                "\t\"example.com/shop/v2/till/v3\"\n\t\"gopkg.in/open.v3\"\n)\n\n"
                                "func a() { shop.Open() }\nfunc b() { v1.Serve() }\n"
                                "func c() { till.Count() }\nfunc d() { open.Open() }\n"}});
    EXPECT_TRUE(has_edge(g, "cmd/main.go:a -calls[resolved]-> shop.go:Open"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "cmd/main.go:b -calls[resolved]-> api/v1/api.go:Serve"))
        << test::reference_edges(g);
    EXPECT_TRUE(has_edge(g, "cmd/main.go:c -calls[resolved]-> till/v3/till.go:Count"))
        << test::reference_edges(g);
    EXPECT_EQ(test::reference_edges(g).find("cmd/main.go:d -calls"), std::string::npos)
        << test::reference_edges(g);
}

using Files = std::map<std::string, std::string>;

const std::string kOrder =
    "package core\n\ntype Order struct{ Total int }\n\nfunc NewOrder() *Order { return nil }\n";
const std::string kPay = "package main\n\nimport \"shop.io/api/core\"\n\n"
                         "func pay(o *core.Order) int { return o.Total }\n";

/// The edges of app/main.go, which imports `shop.io/api/core`, beside `files`.
std::string pays(Files files) {
    files.emplace("app/main.go", kPay);
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    std::string out;
    for (const auto& line : g.dump_edges()) {
        if (line.starts_with("app/main.go:")) {
            out += line + "\n";
        }
    }
    return out;
}

std::string pays_from(const std::string& file) {
    return "app/main.go:pay -reads[resolved]-> " + file + ":Order.Total\n" +
           "app/main.go:pay -references[resolved]-> " + file + ":Order\n";
}

TEST(GoModules, AnotherModuleOfTheRepositoryIsMeantByItsPath) {
    const Files api{{"api/go.mod", "module shop.io/api // the one\n\ngo 1.27\n"},
                    {"api/core/order.go", kOrder}};
    const auto with = [&](Files more) {
        more.insert(api.begin(), api.end());
        return pays(std::move(more));
    };
    const std::string app = "module shop.io/app\n\ngo 1.27\n\nrequire shop.io/api v0.0.0\n";
    const auto here = pays_from("api/core/order.go");
    EXPECT_EQ(with({{"go.work", "go 1.27\n\nuse (\n\t./api\n\t./app\n)\n"}, {"app/go.mod", app}}),
              here);
    EXPECT_EQ(with({{"app/go.mod", app + "\nreplace shop.io/api => ../api\n"}}), here);
    EXPECT_EQ(with({{"app/go.mod", app}}), here); // neither says it: a module here is meant
    // Somewhere else, says the importer's module: a fork, a directory above the repository.
    EXPECT_EQ(with({{"app/go.mod", app + "\nreplace shop.io/api => fork.io/api v1.2.0\n"}}), "");
    EXPECT_EQ(with({{"app/go.mod", app + "\nreplace shop.io/api v0.0.0 => ../../api\n"}}), "");
}

TEST(GoModules, AReplaceLeadsToADirectoryWhateverItsModuleIsCalled) {
    Files files{{"app/go.mod", "module shop.io/app\n\nreplace (\n\tshop.io/x => ./x\n"
                               "\tshop.io/api v1.0.0 => ../forks/api // ours\n)\n"},
                {"forks/api/go.mod", "module fork.io/api\n"},
                {"forks/api/core/order.go", kOrder},
                {"next/core/order.go", kOrder}};
    EXPECT_EQ(pays(files), pays_from("forks/api/core/order.go"));
    // The one of go.work stands for every module it uses.
    files.emplace("go.work", "use ./app\nreplace \"shop.io/api\" => ./next\n");
    EXPECT_EQ(pays(files), pays_from("next/core/order.go"));
}

TEST(GoModules, TheLongestModulePathHasThePackage) {
    // api/core is a module of its own: `shop.io/api/core` is none of shop.io/api's packages.
    EXPECT_EQ(pays({{"app/go.mod", "module shop.io/app\n"},
                    {"api/go.mod", "module shop.io/api\n"},
                    {"api/core/order.go", kOrder},
                    {"core/go.mod", "module shop.io/api/core\n"},
                    {"core/order.go", kOrder}}),
              pays_from("core/order.go"));
}

TEST(GoModules, OfTwoWithOnePathTheOneTheWorkspaceUses) {
    Files files{{"app/go.mod", "module shop.io/app\n"},
                {"api/go.mod", "module shop.io/api\n"},
                {"api/core/order.go", kOrder},
                {"old/api/go.mod", "module shop.io/api\n"},
                {"old/api/core/order.go", kOrder}};
    EXPECT_EQ(pays(files), ""); // which is not told
    files.emplace("go.work", "go 1.27\nuse ./app\nuse ./api\n");
    EXPECT_EQ(pays(files), pays_from("api/core/order.go"));
}

TEST(GoModules, AModuleThatComesOrGoesResolvesItsImportersAgain) {
    CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, {{"app/go.mod", "module shop.io/app\n"},
                   {"app/main.go", kPay},
                   {"api/core/order.go", kOrder}});
    const std::string edge = "app/main.go:pay -references[resolved]-> api/core/order.go:Order";
    EXPECT_FALSE(has_edge(g, edge));
    ASSERT_TRUE(g.set_config("api/go.mod", "module shop.io/api\n"));
    g.settle();
    EXPECT_TRUE(has_edge(g, edge)) << test::reference_edges(g);
    g.remove_config("api/go.mod");
    g.settle();
    EXPECT_FALSE(has_edge(g, edge)) << test::reference_edges(g);
}

} // namespace
