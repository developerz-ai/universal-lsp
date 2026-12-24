// Every official plugin (plugins/<dir>/, compiled in) loads through the plugin
// system against the grammars this binary ships, and every query it declares
// compiles against its grammar — a capture or node name that drifted from the
// vendored grammar fails here, not in a user's editor.
#include "analysis/grammars.hpp"
#include "analysis/parse/route_patterns.hpp"
#include "engine/plugin/official.hpp"
#include "engine/plugin/registry.hpp"

#include <gtest/gtest.h>
#include <tree_sitter/api.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp {
namespace {

plugin::LoadOptions shipped() {
    plugin::LoadOptions options;
    for (const analysis::Grammar& g : analysis::grammars()) {
        options.official_grammars.emplace_back(g.id);
    }
    return options;
}

struct QueryDelete {
    void operator()(TSQuery* q) const noexcept { ts_query_delete(q); }
};

/// Every official plugin's dir name: one test per plugin, so ctest compiles
/// their queries on every core instead of all of them on one.
std::vector<std::string> official_dirs() {
    std::vector<std::string> dirs;
    for (const plugin::Plugin& p : plugin::load_official_plugins(shipped())) {
        dirs.push_back(p.origin.substr(p.origin.rfind('/') + 1));
    }
    return dirs;
}

// Absent, the answer is "candidates": safe, but a decision nobody took.
TEST(OfficialPlugins, EveryPluginSaysWhatAnUnseenNameMeans) {
    for (const plugin::Plugin& p : plugin::load_official_plugins(shipped())) {
        EXPECT_TRUE(p.rules.receivers.unseen_names.has_value())
            << p.origin << "/plugin.lua: set receivers.unseen_names (docs/plugins/authoring.md)";
    }
}

class PluginQueries : public ::testing::TestWithParam<std::string> {};

TEST_P(PluginQueries, EveryQueryCompilesAgainstItsGrammar) {
    const auto plugins = plugin::load_official_plugins(shipped());
    const auto it = std::ranges::find_if(
        plugins, [&](const plugin::Plugin& p) { return p.origin == "plugins/" + GetParam(); });
    ASSERT_NE(it, plugins.end()) << GetParam();
    const plugin::Plugin& p = *it;
    const analysis::Grammar* g = analysis::find_grammar(p.manifest.grammar);
    ASSERT_NE(g, nullptr) << p.origin;
    for (std::size_t k = 0; k < plugin::query_kind_names.size(); ++k) {
        const std::string& text = p.manifest.queries[k];
        if (text.empty()) {
            continue;
        }
        std::uint32_t offset = 0;
        TSQueryError error = TSQueryErrorNone;
        const std::unique_ptr<TSQuery, QueryDelete> query(ts_query_new(
            g->language, text.data(), static_cast<std::uint32_t>(text.size()), &offset, &error));
        EXPECT_NE(query, nullptr) << p.origin << " queries." << plugin::query_kind_names[k]
                                  << ": error " << error << " at byte " << offset << ": "
                                  << text.substr(offset, 60);
    }
}

std::string test_name(std::string name) {
    std::ranges::replace_if(
        name, [](char c) { return std::isalnum(static_cast<unsigned char>(c)) == 0; }, '_');
    return name;
}

INSTANTIATE_TEST_SUITE_P(Official, PluginQueries, ::testing::ValuesIn(official_dirs()),
                         [](const auto& param_info) { return test_name(param_info.param); });

TEST(PluginsOfficial, EveryPluginGetsAQueryTest) {
    EXPECT_GE(official_dirs().size(), 50U) << "the parameterised suite above would run nothing";
}

// A route pattern that does not say what text it needs is run on every file, and
// costs a tenth of an extraction there (analysis/parse/route_patterns.hpp).
TEST(PluginsOfficial, EveryRoutePatternSaysTheTextItNeeds) {
    for (const plugin::Plugin& p : plugin::load_official_plugins(shipped())) {
        const auto split =
            analysis::parse::split_route_patterns(p.manifest.query(plugin::QueryKind::facts));
        EXPECT_FALSE(split.text.found_in("no framework is named here"))
            << p.origin << ": a route pattern lacks (#set! route.text \"...\")";
    }
}

// One query file, three plugins: the TypeScript grammar is two grammars
// (typescript, tsx), and JavaScript shares the ECMAScript part.
std::string after_header(const std::string& query) {
    std::size_t at = 0;
    while (at < query.size() && query[at] == ';') {
        at = query.find('\n', at) + 1;
    }
    return query.substr(at);
}

std::string ecmascript_part(const std::string& facts) {
    const auto body = after_header(facts);
    return body.substr(0, body.find("\n; JavaScript only.") == std::string::npos
                              ? body.find("\n; TypeScript only")
                              : body.find("\n; JavaScript only."));
}

// The grammar of plugins/typescript has no JSX node to match.
std::pair<std::string, std::string> split_jsx(const std::string& query) {
    const auto body = after_header(query);
    const auto at = std::min(body.find("\n; JSX only"), body.size());
    return {body.substr(0, at), body.substr(at)};
}

TEST(PluginsOfficial, TypeScriptFamilySharesItsQueries) {
    const auto plugins = plugin::load_official_plugins(shipped());
    const auto by_name = [&](std::string_view name) -> const plugin::Manifest& {
        return std::ranges::find(plugins, name,
                                 [](const plugin::Plugin& p) { return p.manifest.name; })
            ->manifest;
    };
    const auto& js = by_name("javascript");
    const auto& ts = by_name("typescript");
    const auto& tsx = by_name("tsx");
    using enum plugin::QueryKind;
    for (const auto kind : {facts, locals, outline, folds, injections}) {
        EXPECT_EQ(after_header(ts.query(kind)), split_jsx(tsx.query(kind)).first)
            << "plugins/typescript and plugins/tsx differ in queries."
            << plugin::query_kind_names[static_cast<std::size_t>(kind)];
        EXPECT_EQ(split_jsx(js.query(kind)).second, split_jsx(tsx.query(kind)).second)
            << "plugins/javascript and plugins/tsx differ on JSX in queries."
            << plugin::query_kind_names[static_cast<std::size_t>(kind)];
    }
    EXPECT_EQ(js.query(injections), ts.query(injections));
    EXPECT_EQ(ecmascript_part(js.query(facts)), ecmascript_part(ts.query(facts)));
    EXPECT_FALSE(split_jsx(js.query(facts)).second.empty());
    EXPECT_FALSE(ecmascript_part(js.query(facts)).empty());
}

TEST(PluginsOfficial, LuaServesLuaFiles) {
    const plugin::Registry registry(plugin::load_official_plugins(shipped()));
    registry.warm_this_thread();
    const auto match = registry.for_path("lua/app/init.lua");
    ASSERT_TRUE(match.has_value());
    EXPECT_EQ(match->plugin->manifest.name, "lua");
    EXPECT_EQ(match->language->id, "lua");
}

} // namespace
} // namespace ulsp
