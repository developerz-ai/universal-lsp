// What a file's routes may cost, by construction: a path's length and every
// route name's bytes are bounded per file, and the facts say they are partial
// when a bound cut them. Each test is an input an attacker can write, sized so
// that work growing with its square, or memory with its product, would blow
// the per-test budget.
#include "routes_served.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

struct Counted {
    std::size_t routes = 0;
    std::size_t bytes = 0; // of the routes' names
    bool partial = false;
};

Counted count(const std::string& language, const std::string& text) {
    const auto f = test::extract(language, text);
    Counted out{.routes = 0, .bytes = 0, .partial = f.partial};
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        if (f.defs.kind[d] == extract::DefKind::route) {
            ++out.routes;
            out.bytes += f.str(f.defs.name[d]).size();
        }
    }
    return out;
}

std::string java_paths(std::size_t n, const std::string& stem) {
    std::string out;
    for (std::size_t i = 0; i < n; ++i) {
        // One a line: a file of few long lines is skipped as minified.
        out += (i == 0 ? "\"" : ",\n    \"") + stem + std::to_string(i) + "\"";
    }
    return out;
}

// A 4 KiB class prefix before 5,000 methods: 20 MiB of names if each were
// built, and a prefix as long as a line may be (100 KiB) would be 490 MiB. A
// path past the longest one a route may have is not built at all.
TEST(RouteBudget, ALongPrefixBuildsNoRouteItCannotKeep) {
    std::string text = "@RequestMapping(\"/" + std::string(4 * 1024, 'p') + "\")\nclass C {\n";
    for (int i = 0; i < 5'000; ++i) {
        text +=
            "  @GetMapping(\"/m" + std::to_string(i) + "\") void m" + std::to_string(i) + "() {}\n";
    }
    text += "}\n";
    const auto c = count("java", text);
    EXPECT_EQ(c.routes, 0U);
    EXPECT_TRUE(c.partial);
}

// Rails builds its routes whole, by its own rules: the same bounds hold for
// them. A 4 KiB scope over 1,000 routes keeps none; 20,000 short ones keep
// what fits in the file's bytes.
TEST(RouteBudget, RailsRoutesKeepTheSameBounds) {
    std::string text =
        "Rails.application.routes.draw do\n  scope '/" + std::string(4 * 1024, 's') + "' do\n";
    for (int i = 0; i < 1'000; ++i) {
        text += "    get '/m" + std::to_string(i) + "', to: 'pages#a'\n";
    }
    text += "  end\nend\n";
    auto c = count("ruby", text);
    EXPECT_EQ(c.routes, 0U);
    EXPECT_TRUE(c.partial);
    text = "Rails.application.routes.draw do\n  scope '/" + std::string(1'000, 's') + "' do\n";
    for (int i = 0; i < 20'000; ++i) {
        text += "    get '/m" + std::to_string(i) + "', to: 'pages#a'\n";
    }
    text += "  end\nend\n";
    c = count("ruby", text);
    EXPECT_GT(c.routes, 0U);
    EXPECT_LE(c.bytes, std::size_t{1} << 20);
    EXPECT_TRUE(c.partial);
}

// 10,000 short paths under a 2 KiB prefix: what the names may take is bounded
// per file, and what is past it is said to be missing.
TEST(RouteBudget, RouteNamesAreBoundedPerFile) {
    std::string text = "@RequestMapping(\"/" + std::string(2'000, 'p') + "\")\nclass C {\n";
    for (int i = 0; i < 10'000; ++i) {
        text +=
            "  @GetMapping(\"/m" + std::to_string(i) + "\") void m" + std::to_string(i) + "() {}\n";
    }
    text += "}\n";
    const auto c = count("java", text);
    EXPECT_GT(c.routes, 0U);
    EXPECT_LE(c.bytes, std::size_t{1} << 20);
    EXPECT_TRUE(c.partial);
}

// 30,000 paths in one annotation: each is merged into the route once, not
// compared with every path before it.
TEST(RouteBudget, ManyPathsOfOneAnnotationMergeInLinearTime) {
    const auto text =
        "class C {\n  @GetMapping({" + java_paths(30'000, "/a") + "}) void m() {}\n}\n";
    const auto c = count("java", text);
    EXPECT_EQ(c.routes, 30'000U);
    EXPECT_FALSE(c.partial);
}

// 3,000 class paths over 3,000 methods: one holder per region, and each
// method reads the bounded product, never all 3,000 paths.
TEST(RouteBudget, ManyPrefixesOfOneRegionAreHeldOnce) {
    std::string text = "@RequestMapping({" + java_paths(3'000, "/p") + "})\nclass C {\n";
    for (int i = 0; i < 3'000; ++i) {
        text +=
            "  @GetMapping(\"/m" + std::to_string(i) + "\") void m" + std::to_string(i) + "() {}\n";
    }
    text += "}\n";
    const auto c = count("java", text);
    EXPECT_EQ(c.routes, 3'000U * 16U); // the most ways one route is reached
    EXPECT_TRUE(c.partial);            // the rest are missing, and said to be
}

// 5,000 routes on one line, then 700 KiB of blanks (the file stays under the
// 1 MiB it may have): the line is trimmed once, not again for each route on it.
TEST(RouteBudget, ALongLineIsTrimmedOnce) {
    std::string text = "function show() {}\n" + std::string(70'000, '\n');
    const auto line = static_cast<std::uint32_t>(text.size());
    for (int i = 0; i < 5'000; ++i) {
        text += "app.get('/x',show);";
    }
    const auto end = static_cast<std::uint32_t>(text.size());
    text += std::string(700 * 1024, ' ') + "\n";
    const auto f = test::extract("typescript", text);
    std::size_t routes = 0;
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        if (f.defs.kind[d] == extract::DefKind::route) {
            ++routes;
            ASSERT_EQ(f.defs.signature[d], (extract::Span{line, end}));
        }
    }
    EXPECT_EQ(routes, 5'000U);
}

} // namespace
