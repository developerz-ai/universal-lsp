// Routes where reading them could go wrong or slow: a resource's empty list of
// actions, the actions a convention names, the rows a route adds beside its
// language's own columns, ASP.NET attributes and groups in every arrangement,
// and a line so long that a rescan per route would be quadratic.
#include "facts_invariants.hpp"
#include "routes_served.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

using test::served;

const std::string kComposer = "{\"autoload\": {\"psr-4\": {\"App\\\\\": \"app/\"}}}";

TEST(RouteReads, AnEmptyListOfActionsIsNone) {
    EXPECT_EQ(served({{"composer.json", kComposer},
                      {"app/U.php", "<?php\nnamespace App;\n"
                                    "class U { function index() {} function show() {} }\n"},
                      {"routes/web.php", "<?php\nuse App\\U;\n"
                                         "Route::resource('users', U::class)->only([]);\n"}}),
              "");
    EXPECT_EQ(served({{"lib/router.ex", "defmodule MyWeb.Router do\n"
                                        "  scope \"/\", MyWeb do\n"
                                        "    resources \"/posts\", PostController, only: []\n"
                                        "  end\nend\n"},
                      {"lib/post.ex", "defmodule MyWeb.PostController do\n"
                                      "  def index(c, p), do: c\nend\n"}}),
              "");
}

// `Route::resource('photos', PhotoController::class)` names the class; that it
// has an `index` is Laravel's convention, not the source's.
TEST(RouteReads, AResourcesActionsAreTheConventionsGuess) {
    EXPECT_EQ(served({{"composer.json", kComposer},
                      {"app/U.php", "<?php\nnamespace App;\nclass U { function index() {} }\n"},
                      {"routes/web.php", "<?php\nuse App\\U;\n"
                                         "Route::resource('users', U::class)->only(['index']);\n"
                                         "Route::get('/all', [U::class, 'index']);\n"}}),
              "GET /all -> app/U.php:App::U::index\n"
              "GET /users ~ app/U.php:App::U::index\n");
}

TEST(RouteReads, ARustRouteHasACellInEveryColumnItsLanguageFills) {
    const std::string text = "fn main() {\n    fn inner() {}\n}\n"
                             "#[get(\"/x\")]\nasync fn one() {}\n";
    const auto f = test::extract("rust", text);
    ASSERT_FALSE(f.defs.block.empty()) << "no item in a block: the column is not exercised";
    EXPECT_EQ(f.defs.block.size(), f.defs.size());
    test::expect_well_formed(f, text);
}

TEST(RouteReads, AspNetAttributesInOneListOrAnother) {
    EXPECT_EQ(served({{"Items.cs", "[Route(\"api\")]\npublic class ItemsController {\n"
                                   "  [HttpGet, Route(\"items\")] public void List() {}\n"
                                   "  [Route(\"one\"), HttpPost] public void Make() {}\n"
                                   "  [Route(\"/health\")][HttpGet] public void Health() {}\n"
                                   "  [HttpPut][Route(\"~/raw\")] public void Raw() {}\n"
                                   "  [HttpDelete, Route(\"/gone\")] public void Gone() {}\n}\n"}}),
              "DELETE /gone -> Items.cs:ItemsController.Gone\n"
              "GET /api/items -> Items.cs:ItemsController.List\n"
              "GET /health -> Items.cs:ItemsController.Health\n"
              "POST /api/one -> Items.cs:ItemsController.Make\n"
              "PUT /raw -> Items.cs:ItemsController.Raw\n");
}

TEST(RouteReads, AnInlineGroupGoesBeforeItsRoutes) {
    EXPECT_EQ(served({{"Program.cs", "static class Program {\n  static void Show() {}\n"
                                     "  static void Main() {\n"
                                     "    app.MapGroup(\"/api\").MapGet(\"/items\", Show);\n"
                                     "  }\n}\n"}}),
              "GET /api/items -> Program.cs:Program.Show\n");
}

// Known gap, pinned: a group of a group written inline gives only the inner
// prefix. The day the outer one is joined too, this fails.
TEST(RouteReads, AGroupOfAnInlineGroupGivesOnlyTheInnerPrefix) {
    EXPECT_EQ(served({{"Program.cs", "static class Program {\n  static void Show() {}\n"
                                     "  static void Main() {\n"
                                     "    app.MapGroup(\"/api\").MapGroup(\"/v1\").MapGet(\"/i\", "
                                     "Show);\n  }\n}\n"}}),
              "GET /v1/i -> Program.cs:Program.Show\n");
}

// One long line of routes, each a call: every route's signature is that line,
// and placing each call's receiver (bindings) reads where it was spelled, never
// searches the source for it again: libc++'s rfind of a string scans from the
// file's start, 49 s for 20,000 of these on macOS. What guards that is the
// signature of bindings_into, which is given the places; this pins the answer.
// Blank lines first (what the minified check samples), or the file is not read.
TEST(RouteReads, ManyRoutesOnOneLineAreReadOnce) {
    constexpr std::size_t n = 5'000;
    constexpr std::string_view route = "app.get('/x',show);";
    std::string text = "function show() {}\n" + std::string(70'000, '\n');
    const auto line = static_cast<std::uint32_t>(text.size());
    for (std::size_t i = 0; i < n; ++i) {
        text += route;
    }
    const auto f = test::extract("typescript", text);
    std::size_t routes = 0;
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        if (f.defs.kind[d] == extract::DefKind::route) {
            ++routes;
            ASSERT_EQ(f.defs.signature[d],
                      (extract::Span{line, static_cast<std::uint32_t>(text.size())}));
        }
    }
    EXPECT_EQ(routes, n);
}

} // namespace
