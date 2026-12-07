// Every official plugin (plugins/<dir>/, compiled in) loads through the plugin
// system against the grammars this binary ships, and every query it declares
// compiles against its grammar — a capture or node name that drifted from the
// vendored grammar fails here, not in a user's editor.
#include "analysis/grammars.hpp"
#include "engine/plugin/registry.hpp"

#include <gtest/gtest.h>
#include <tree_sitter/api.h>

#include <cstdint>
#include <memory>
#include <string>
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

TEST(PluginsOfficial, EveryQueryCompilesAgainstItsGrammar) {
    const auto plugins = plugin::load_official_plugins(shipped());
    ASSERT_FALSE(plugins.empty());
    for (const plugin::Plugin& p : plugins) {
        const auto& grammar = std::get<plugin::OfficialGrammar>(p.manifest.grammar);
        const analysis::Grammar* g = analysis::find_grammar(grammar.id);
        ASSERT_NE(g, nullptr) << p.origin;
        for (std::size_t k = 0; k < plugin::query_kind_names.size(); ++k) {
            const std::string& text = p.manifest.queries[k];
            if (text.empty()) {
                continue;
            }
            std::uint32_t offset = 0;
            TSQueryError error = TSQueryErrorNone;
            const std::unique_ptr<TSQuery, QueryDelete> query(
                ts_query_new(g->language, text.data(), static_cast<std::uint32_t>(text.size()),
                             &offset, &error));
            EXPECT_NE(query, nullptr)
                << p.origin << " queries." << plugin::query_kind_names[k] << ": error " << error
                << " at byte " << offset << ": " << text.substr(offset, 60);
        }
    }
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
