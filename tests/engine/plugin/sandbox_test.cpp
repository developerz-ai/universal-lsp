// What a plugin's Lua can and cannot reach (engine/plugin/sandbox.hpp). Each
// probe runs as a real callback through the registry, as a plugin would.
#include "engine/plugin/lua_state.hpp"
#include "plugin_fixture.hpp"

#include <gtest/gtest.h>

namespace ulsp::plugin {
namespace {

using test::first_callback;
using test::from_source;
using test::with_callback;

core::Result<Value> run(const std::string& body) {
    const Registry registry = test::registry_of({from_source(with_callback("t", body))});
    const Plugin& p = registry.plugins().front();
    return registry.call(p, first_callback(p), {});
}

bool truthy(const std::string& expr) {
    const auto r = run("return " + expr);
    if (!r.has_value()) {
        ADD_FAILURE() << expr << ": " << r.error().what();
        return false;
    }
    const auto* b = std::get_if<bool>(&r.value());
    return b != nullptr && *b;
}

std::string refused(const std::string& body) {
    const auto r = run(body);
    if (r.has_value()) {
        ADD_FAILURE() << body << " was allowed";
        return {};
    }
    EXPECT_EQ(r.error().code(), core::ErrorCode::plugin) << r.error().what();
    return r.error().problem();
}

TEST(EnginePluginSandbox, DangerousLibrariesAreAbsent) {
    for (const char* name : {"io", "debug", "package", "require", "dofile", "loadfile", "print",
                             "collectgarbage", "coroutine"}) {
        EXPECT_TRUE(truthy(std::string(name) + " == nil")) << name;
    }
    EXPECT_TRUE(truthy("string.dump == nil"));
}

TEST(EnginePluginSandbox, OsKeepsOnlyClock) {
    EXPECT_TRUE(truthy("type(os.clock()) == 'number'"));
    EXPECT_TRUE(truthy("os.execute == nil and os.getenv == nil and os.remove == nil"));
    EXPECT_TRUE(truthy("next(os, next(os)) == nil")); // exactly one key
}

TEST(EnginePluginSandbox, SafeLibrariesWork) {
    EXPECT_TRUE(truthy("('a.b.c'):gsub('%.', '/') == 'a/b/c'"));
    EXPECT_TRUE(truthy("math.max(1, 3) == 3 and table.concat({'a', 'b'}, '-') == 'a-b'"));
    EXPECT_TRUE(truthy("utf8.len('h\\u{e9}') == 2 and select('#', 1, 2) == 2"));
    EXPECT_TRUE(truthy("pcall(error, 'x') == false"));
}

// Two states that live at once, so that nothing in them has one address. With Lua's own seed,
// which is made of addresses and the time, a plugin that walks its tables gives another result in
// each.
TEST(EnginePluginSandbox, EveryStateWalksATableInOneOrder) {
    const auto source = with_callback("t", "local t, out = {}, {} "
                                           "for i = 1, 200 do t['key' .. i] = i end "
                                           "for k in pairs(t) do out[#out + 1] = k end "
                                           "return out");
    const auto walked = [&](LuaState& state) {
        const Chunk chunk = state.load(source, "mem/plugin.lua");
        const auto refs = state.pin(source, "mem/plugin.lua", chunk.callbacks);
        return state.call(refs.at(0), {}, "walk").value();
    };
    LuaState one;
    LuaState other;
    const Value keys = walked(one);
    EXPECT_EQ(std::get<std::vector<std::string>>(keys).size(), 200U);
    EXPECT_EQ(keys, walked(other));
}

TEST(EnginePluginSandbox, EscapeAttemptsAreRefused) {
    EXPECT_NE(refused("return io.open('/etc/passwd')").find("global 'io'"), std::string::npos);
    EXPECT_NE(refused("return require 'os'").find("global 'require'"), std::string::npos);
    EXPECT_NE(refused("return package.loadlib('libc.so.6', 'system')").find("global 'package'"),
              std::string::npos);
    EXPECT_NE(refused("return os.execute('true')").find("field 'execute'"), std::string::npos);
    EXPECT_NE(refused("return debug.getregistry()").find("global 'debug'"), std::string::npos);
}

TEST(EnginePluginSandbox, LoadRefusesBytecode) {
    const auto r = run("local f, err = load('\\27LuaT\\0\\25\\147') return err");
    ASSERT_TRUE(r.has_value()) << r.error().what();
    EXPECT_NE(std::get<std::string>(r.value()).find("attempt to load a binary chunk"),
              std::string::npos);
    EXPECT_NE(refused("return load(function() return nil end)").find("reader functions"),
              std::string::npos);
}

TEST(EnginePluginSandbox, LoadedTextRunsSandboxedInItsOwnEnvironment) {
    EXPECT_TRUE(truthy("load('return io')() == nil"));
    EXPECT_TRUE(truthy("(function() load('leak = 1')() return leak == nil end)()"));
    EXPECT_TRUE(truthy("load('return x', 'c', 't', { x = 7 })() == 7"));
}

TEST(EnginePluginSandbox, FinalizersAreRefused) {
    EXPECT_NE(refused("setmetatable({}, { __gc = function() while true do end end })")
                  .find("__gc is refused"),
              std::string::npos);
    EXPECT_TRUE(truthy("getmetatable(setmetatable({}, { __index = {} })) ~= nil"));
}

TEST(EnginePluginSandbox, StringMetatableIsHidden) {
    EXPECT_TRUE(truthy("getmetatable('') == false"));
}

TEST(EnginePluginSandbox, CFunctionsTheHookCannotSeeAreBounded) {
    EXPECT_TRUE(truthy("string.rep('', 1e18) == '' and string.rep('ab', 3, ',') == 'ab,ab,ab'"));
    EXPECT_NE(refused("return string.rep('a', 5000):find('.-.-.-.-b')").find("pattern too costly"),
              std::string::npos);
    EXPECT_NE(refused("for w in string.rep('a', 20000):gmatch('a.-b') do end").find("too costly"),
              std::string::npos);
    EXPECT_TRUE(truthy("string.rep('a', 5000):find('ab', 1, true) == nil"));
    EXPECT_TRUE(truthy("('lib/a/b.lua'):match('^(.-)/(.-)%.lua$') == 'lib'"));
    EXPECT_NE(refused("table.move({}, 1, 1 << 40, 2)").find("range too large"), std::string::npos);
    EXPECT_TRUE(truthy("table.move({1, 2, 3}, 1, 3, 2)[3] == 2"));
}

// Each of these ran for hours inside one C call, where no instruction is counted.
TEST(EnginePluginSandbox, TableFunctionsRefuseALengthNoTableHas) {
    // 63 entries whose border (`#t`) is 2^62, without a metatable: one constructor, so
    // that they stay in the hash part.
    const std::string sparse =
        "local s = 'return {' for k = 62, 0, -1 do s = s .. '[1 << ' .. k .. \"]='x',\" end\n"
        "local t = load(s .. '}')() assert(#t == 1 << 62)\n";
    const std::string made_up =
        "local t = setmetatable({}, { __len = function() return 1 << 30 end })\n";
    for (const std::string& table : {sparse, made_up}) {
        for (const char* use :
             {"table.insert(t, 2, 'y')", "table.remove(t, 2)", "table.sort(t, tonumber)",
              "return table.concat(t)", "return table.unpack(t)"}) {
            EXPECT_NE(refused(table + use).find("table."), std::string::npos) << use;
        }
    }
    // An endless list of "" that costs no memory.
    EXPECT_NE(refused("local t = setmetatable({}, { __index = getmetatable, __metatable = '' })\n"
                      "return table.concat(t, '', 1, math.maxinteger)")
                  .find("table.concat"),
              std::string::npos);
    EXPECT_TRUE(truthy("(function() local t = {3, 1, 2} table.sort(t) table.insert(t, 1, 0) "
                       "return table.remove(t) == 3 and table.concat(t, ',') == '0,1,2' and "
                       "select('#', table.unpack(t)) == 3 end)()"));
}

TEST(EnginePluginSandbox, ALongPatternCostsItsLengthToo) {
    EXPECT_NE(refused("return string.find(string.rep('a', 4 << 20), string.rep('a', 2 << 20) .. "
                      "'b')")
                  .find("pattern too costly"),
              std::string::npos);
    EXPECT_NE(refused("return string.find(string.rep('b', 4 << 20), '[' .. string.rep('a', 2 << "
                      "20) .. ']')")
                  .find("pattern too costly"),
              std::string::npos);
}

TEST(EnginePluginSandbox, PluginLuaTopLevelIsSandboxedToo) {
    EXPECT_NO_THROW((void)from_source(
        test::manifest("t", "  description = (io == nil and os.execute == nil) and 'ok' or "
                            "error('escaped'),\n")));
}

TEST(EnginePluginSandbox, PluginsCannotReachEachOthersGlobals) {
    std::vector<Plugin> plugins;
    plugins.push_back(from_source(
        with_callback("a", "string.upper = nil\nshared = 1\nreturn string.upper == nil")));
    plugins.push_back(
        from_source(with_callback("b", "return string.upper ~= nil and shared == nil")));
    const Registry registry = test::registry_of(std::move(plugins));
    for (const Plugin& p : registry.plugins()) {
        const auto r = registry.call(p, first_callback(p), {});
        ASSERT_TRUE(r.has_value()) << r.error().what();
        EXPECT_TRUE(std::get<bool>(r.value())) << p.manifest.name;
    }
    EXPECT_TRUE(truthy("('x'):upper() == 'X'")); // the shared string metatable is untouched
}

TEST(EnginePluginSandbox, CallbackResultsOutsideValueAreErrors) {
    EXPECT_NE(refused("return function() end").find("returned a function"), std::string::npos);
    EXPECT_NE(refused("return { 1, 2 }").find("not a list of strings"), std::string::npos);
    const auto list = run("return { 'a', 'b' }");
    ASSERT_TRUE(list.has_value()) << list.error().what();
    EXPECT_EQ(std::get<std::vector<std::string>>(list.value()),
              (std::vector<std::string>{"a", "b"}));
}

TEST(EnginePluginSandbox, ArgumentCountIsCapped) {
    const Registry registry = test::registry_of({from_source(with_callback("t", "return 1"))});
    const Plugin& p = registry.plugins().front();
    const std::vector<Value> args(17, std::string("x"));
    const auto r = registry.call(p, first_callback(p), args);
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().problem(), "a callback takes at most 16 arguments");
}

TEST(EnginePluginSandbox, ArgumentsArriveAsLuaValues) {
    const Registry registry = test::registry_of({from_source(with_callback(
        "t", "return type(spec) .. ':' .. tostring(spec) .. ':' .. math.type(from)"))});
    const Plugin& p = registry.plugins().front();
    const std::vector<Value> args{std::string("x"), std::int64_t{3}};
    const auto r = registry.call(p, first_callback(p), args);
    ASSERT_TRUE(r.has_value()) << r.error().what();
    EXPECT_EQ(std::get<std::string>(r.value()), "string:x:integer");
}

} // namespace
} // namespace ulsp::plugin
