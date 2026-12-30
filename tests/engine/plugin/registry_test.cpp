// Several plugins in one registry, each scoped to its own files; callbacks on
// per-thread Lua states.
#include "engine/core/thread_pool.hpp"
#include "engine/plugin/official.hpp"
#include "plugin_fixture.hpp"

#include <gtest/gtest.h>

namespace ulsp::plugin {
namespace {

const std::filesystem::path toy_dir = std::filesystem::path(ULSP_PLUGIN_FIXTURES) / "toy-lang";

std::vector<Plugin> three_plugins() {
    std::vector<Plugin> plugins = load_official_plugins(test::options());
    plugins.push_back(load_plugin_dir(toy_dir, test::options()));
    plugins.push_back(test::from_source(
        "return { name = 'cfg', version = '0.1.0', engine = '>=1.0', languages = { { id = 'cfg', "
        "extensions = { '.cfg', '.d.cfg' }, filenames = { 'Cfgfile' } } }, grammar = { official "
        "= 'json' } }"));
    return plugins;
}

std::string language_of(const std::optional<LanguageMatch>& match) {
    return match.has_value() ? match->language->id : "(none)";
}

TEST(EnginePluginRegistry, EachPluginStaysScopedToItsFiles) {
    const Registry r(three_plugins());
    EXPECT_EQ(language_of(r.for_path("src/a.lua")), "lua");
    EXPECT_EQ(language_of(r.for_path("x.toy")), "toy");
    EXPECT_EQ(language_of(r.for_path("x.toy.txt")), "toy"); // longest extension first
    EXPECT_EQ(language_of(r.for_path("x.txt")), "(none)");
    EXPECT_EQ(language_of(r.for_path("deep/dir/Toyfile")), "toy");
    EXPECT_EQ(language_of(r.for_path(".luacheckrc")), "lua");
    EXPECT_EQ(language_of(r.for_path("a.d.cfg")), "cfg");
    EXPECT_EQ(language_of(r.for_path("Jenkinsfile")), "(none)");
    EXPECT_EQ(language_of(r.for_language("cfg")), "cfg");
    EXPECT_EQ(language_of(r.for_language("python")), "python");
    EXPECT_EQ(language_of(r.for_language("cobol")), "(none)");
    EXPECT_EQ(r.for_path("x.toy")->plugin->manifest.name, "toy-lang");
}

TEST(EnginePluginRegistry, ShebangSelectsByInterpreter) {
    const Registry r(three_plugins());
    EXPECT_EQ(language_of(r.for_shebang("#!/usr/bin/env lua5.4")), "lua");
    EXPECT_EQ(language_of(r.for_shebang("#!/usr/bin/luajit")), "lua");
    EXPECT_EQ(language_of(r.for_shebang("#!/usr/bin/env -S toy --fast")), "toy");
    EXPECT_EQ(language_of(r.for_shebang("#!/usr/bin/awk -f")), "(none)");
    EXPECT_EQ(language_of(r.for_shebang("#!/usr/bin/env luarocks")), "(none)");
    EXPECT_EQ(language_of(r.for_shebang("print('no shebang')")), "(none)");
}

TEST(EnginePluginRegistry, TwoPluginsClaimingOneExtensionIsAnError) {
    std::vector<Plugin> plugins = load_official_plugins(test::options());
    plugins.push_back(test::from_source(
        "return { name = 'other', version = '0.1.0', engine = '>=1.0', languages = { { id = "
        "'other', extensions = { '.lua' } } }, grammar = { official = 'lua' } }"));
    try {
        const Registry r(std::move(plugins));
        FAIL() << "expected PluginError";
    } catch (const core::PluginError& e) {
        EXPECT_STREQ(e.what(), "plugin error at plugin::Registry: extension \".lua\" is claimed by "
                               "both plugins/lua (lua) and mem (other) (fix: keep one plugin per "
                               "extension)");
    }
}

TEST(EnginePluginRegistry, DuplicatePluginNamesAreAnError) {
    std::vector<Plugin> plugins;
    plugins.push_back(test::from_source(test::manifest("dup")));
    plugins.push_back(test::from_source(test::manifest("dup")));
    EXPECT_THROW(Registry{std::move(plugins)}, core::PluginError);
}

TEST(EnginePluginRegistry, TwoPluginsCannotShareOneExtension) {
    const auto sharing = [](const std::string& name) {
        return test::from_source("return { name = \"" + name +
                                 "\", version = \"0.1.0\", engine = \">=1.0\",\n"
                                 "languages = { { id = \"" +
                                 name + "\", extensions = { \"." + name +
                                 "\" }, shared_extensions = { \".h\" }, "
                                 "content_markers = { \"a b\" } } },\n"
                                 "grammar = { official = \"lua\" } }\n");
    };
    std::vector<Plugin> plugins;
    plugins.push_back(sharing("one"));
    plugins.push_back(sharing("two"));
    try {
        const Registry registry{std::move(plugins)};
        FAIL() << "expected PluginError";
    } catch (const core::PluginError& e) {
        const std::string what = e.what();
        EXPECT_NE(what.find("shared_extensions \".h\" is claimed by both"), std::string::npos)
            << what;
        EXPECT_NE(what.find("(one)"), std::string::npos) << what;
        EXPECT_NE(what.find("(two)"), std::string::npos) << what;
    }
}

TEST(EnginePluginRegistry, CommunityCallbackRunsThroughTheRegistry) {
    const Registry r(three_plugins());
    const Plugin& toy = *r.for_language("toy")->plugin;
    const CallbackRef fn = toy.rules.imports.resolvers.at(1).callback.value();
    const std::vector<Value> vendored{std::string("@std"), std::string("main.toy")};
    const auto hit = r.call(toy, fn, vendored);
    ASSERT_TRUE(hit.has_value()) << hit.error().what();
    EXPECT_EQ(std::get<std::string>(hit.value()), "vendor/std.toy");
    const std::vector<Value> plain{std::string("util"), std::string("main.toy")};
    const auto miss = r.call(toy, fn, plain);
    ASSERT_TRUE(miss.has_value()) << miss.error().what();
    EXPECT_TRUE(std::holds_alternative<std::monostate>(miss.value())); // nil: no answer
    EXPECT_EQ(r.stats(toy).calls, 2U);
}

// One callback had each thread load every plugin there is: 22 million instructions and 1.4 MB for
// the official ones, of which none has any.
TEST(EnginePluginRegistry, AThreadLoadsThePluginsThatHaveCallbacksAlone) {
    const Registry r =
        test::registry_of({test::from_source("for i = 1, 100000 do end\n" + test::manifest("long")),
                           test::from_source(test::with_callback("t", "return spec"))},
                          {.load_instructions = 10'000});
    const Plugin& p = r.plugins().back();
    const std::vector<Value> args{std::string("a"), std::string("b")};
    const auto result = r.call(p, test::first_callback(p), args);
    ASSERT_TRUE(result.has_value()) << result.error().what();
    EXPECT_EQ(std::get<std::string>(result.value()), "a");
}

TEST(EnginePluginRegistry, ForeignPluginOrSlotIsABug) {
    const Registry r(three_plugins());
    const Plugin stranger = load_plugin_dir(toy_dir, test::options());
    EXPECT_THROW((void)r.call(stranger, CallbackRef{0}, {}), core::InvariantError);
    const Plugin& toy = *r.for_language("toy")->plugin;
    EXPECT_THROW((void)r.call(toy, CallbackRef{7}, {}), core::InvariantError);
}

TEST(EnginePluginRegistry, LuaErrorInACallbackIsCountedAndUnknown) {
    const Registry r =
        test::registry_of({test::from_source(test::with_callback("t", "error('nope')"))});
    const Plugin& p = r.plugins().front();
    const auto result = r.call(p, test::first_callback(p), {});
    ASSERT_FALSE(result.has_value());
    EXPECT_STREQ(result.error().what(),
                 "plugin error at t: imports.resolvers[1].fn: mem/plugin.lua:6: nope (fix: fix the "
                 "callback; until then this resolves to unknown)");
    EXPECT_EQ(r.stats(p).errors, 1U);
    EXPECT_EQ(r.stats(p).budget_exceeded, 0U);
}

// Each worker thread gets its own Lua state (TSan: label concurrency). Runaway
// and normal calls interleave across threads; counters add up exactly.
TEST(EnginePluginRegistry, WorkerThreadsEachOwnAState) {
    const Registry r = test::registry_of({test::from_source(test::with_callback(
        "t", "if spec == 'loop' then while true do end end\nreturn spec .. '@' .. from"))});
    const Plugin& p = r.plugins().front();
    const CallbackRef fn = test::first_callback(p);
    constexpr int tasks = 32;
    constexpr int calls = 20;
    std::atomic<int> wrong{0};
    {
        core::BackgroundPool pool(4);
        std::vector<core::TaskHandle> handles;
        for (int t = 0; t < tasks; ++t) {
            handles.push_back(pool.submit(1, [&, t](const std::stop_token&) {
                for (int i = 0; i < calls; ++i) {
                    const std::string spec = i % 10 == 0 ? "loop" : std::to_string(t);
                    const std::vector<Value> args{spec, std::to_string(i)};
                    const auto result = r.call(p, fn, args);
                    const bool ok = spec == "loop" ? !result.has_value()
                                                   : result.has_value() &&
                                                         std::get<std::string>(result.value()) ==
                                                             spec + "@" + std::to_string(i);
                    wrong += ok ? 0 : 1;
                }
            }));
        }
        for (const auto& h : handles) {
            h.wait();
        }
    }
    EXPECT_EQ(wrong.load(), 0);
    EXPECT_EQ(r.stats(p).calls, std::uint64_t{tasks * calls});
    EXPECT_EQ(r.stats(p).budget_exceeded, std::uint64_t{tasks * calls / 10});
}

} // namespace
} // namespace ulsp::plugin
