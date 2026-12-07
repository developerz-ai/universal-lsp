// Every vendored runtime dependency the engine will build on compiles inside our
// -Werror flag set, links, and does one real thing — under the dev preset and
// under ASan + UBSan. A pin bump that breaks any of them fails here first, not in
// whichever slice happens to touch that dependency next.
#include <ankerl/unordered_dense.h>
#include <asio/io_context.hpp>
#include <asio/steady_timer.hpp>
#include <gtest/gtest.h>
#include <lua.hpp>
#include <mimalloc.h>
#include <xxhash.h>
#include <yyjson.h>

#include <chrono>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>

namespace {

TEST(EngineDepsSmoke, YyjsonRoundTrips) {
    constexpr std::string_view text = R"({"jsonrpc":"2.0","id":7,"params":[1,2]})";

    struct DocFree {
        void operator()(yyjson_doc* d) const noexcept { yyjson_doc_free(d); }
    };

    const std::unique_ptr<yyjson_doc, DocFree> doc{yyjson_read(text.data(), text.size(), 0)};
    ASSERT_NE(doc, nullptr);
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    EXPECT_EQ(yyjson_get_int(yyjson_obj_get(root, "id")), 7);
    EXPECT_EQ(yyjson_arr_size(yyjson_obj_get(root, "params")), 2U);

    struct CharFree {
        void operator()(char* p) const noexcept { std::free(p); }
    };

    const std::unique_ptr<char, CharFree> out{yyjson_write(doc.get(), 0, nullptr)};
    ASSERT_NE(out, nullptr);
    EXPECT_EQ(std::string_view{out.get()}, text);
}

TEST(EngineDepsSmoke, UnorderedDenseMapsAndFinds) {
    ankerl::unordered_dense::map<std::string, int> map;
    map["alpha"] = 1;
    map["beta"] = 2;
    EXPECT_EQ(map.size(), 2U);
    EXPECT_EQ(map.at("beta"), 2);
    EXPECT_EQ(map.find("gamma"), map.end());
}

TEST(EngineDepsSmoke, XxhashMatchesTheReferenceVector) {
    // Published XXH64 of the empty input with seed 0.
    EXPECT_EQ(XXH64("", 0, 0), 0xEF46DB3751D8E999ULL);
    EXPECT_EQ(XXH3_64bits("abc", 3), XXH3_64bits("abc", 3));
    EXPECT_NE(XXH3_64bits("abc", 3), XXH3_64bits("abd", 3));
}

void* lua_alloc(void* /*ud*/, void* ptr, size_t /*old_size*/, size_t new_size) {
    if (new_size == 0) {
        std::free(ptr);
        return nullptr;
    }
    return std::realloc(ptr, new_size);
}

struct LuaClose {
    void operator()(lua_State* L) const noexcept { lua_close(L); }
};

using LuaPtr = std::unique_ptr<lua_State, LuaClose>;

TEST(EngineDepsSmoke, LuaEvaluates) {
    const LuaPtr L{lua_newstate(lua_alloc, nullptr)};
    ASSERT_NE(L, nullptr);
    ASSERT_EQ(luaL_loadstring(L.get(), "return 6 * 7"), LUA_OK);
    ASSERT_EQ(lua_pcall(L.get(), 0, 1, 0), LUA_OK);
    EXPECT_EQ(lua_tointeger(L.get(), -1), 42);
}

TEST(EngineDepsSmoke, LuaCountHookStopsARunawayScript) {
    // The plugin budget mechanism: a count hook that raises ends an infinite loop
    // instead of hanging the worker.
    const LuaPtr L{lua_newstate(lua_alloc, nullptr)};
    ASSERT_NE(L, nullptr);
    lua_sethook(
        L.get(), [](lua_State* s, lua_Debug* /*ar*/) { luaL_error(s, "budget exhausted"); },
        LUA_MASKCOUNT, 10000);
    ASSERT_EQ(luaL_loadstring(L.get(), "while true do end"), LUA_OK);
    ASSERT_EQ(lua_pcall(L.get(), 0, 0, 0), LUA_ERRRUN);
    EXPECT_NE(std::string_view{lua_tostring(L.get(), -1)}.find("budget exhausted"),
              std::string_view::npos);
}

TEST(EngineDepsSmoke, AsioRunsAnAlreadyExpiredTimer) {
    // Expiry is "now", so run() returns as soon as the handler fires — no real wait.
    asio::io_context io;
    asio::steady_timer timer{io, std::chrono::steady_clock::now()};
    bool fired = false;
    timer.async_wait([&fired](const std::error_code& ec) { fired = !ec; });
    EXPECT_EQ(io.run(), 1U);
    EXPECT_TRUE(fired);
}

TEST(EngineDepsSmoke, MimallocAllocatesThroughItsOwnApi) {
    void* p = mi_malloc(64);
    ASSERT_NE(p, nullptr);
    EXPECT_GE(mi_usable_size(p), 64U);
    mi_free(p);
}

} // namespace
