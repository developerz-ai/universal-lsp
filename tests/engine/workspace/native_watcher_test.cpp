// Every platform's own kernel feed under a workspace: what is on disk when `settle` is called is in
// the table when it returns, save after save. The feeds differ in when they give an event and in
// how many at a time (docs/engine/filesystem-changes.md).
#include "../core/temp_dir.hpp"
#include "engine/core/clock.hpp"
#include "engine/watch/watcher.hpp"
#include "engine/workspace/workspace.hpp"

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::workspace;

TEST(EngineNativeWatcher, EachSettleHasEverySaveBeforeIt) {
    const ulsp::test::TempDir dir;
    ulsp::core::BackgroundPool pool{2};
    const ulsp::core::SystemClock clock;
    constexpr std::array<std::string_view, 3> names{"a.c", "b.c", "src/c.c"};
    fs::create_directories(dir.path() / "src");
    std::string text = "int x;";
    std::map<std::string_view, ulsp::core::Hash128> saved;
    const auto save = [&](std::string_view name) {
        text += '/'; // another size each time: no save is hidden by a clock that is coarse
        std::ofstream(dir.path() / name, std::ios::binary) << text;
        saved.insert_or_assign(name, ulsp::core::hash128(text));
    };
    for (const auto name : names) {
        save(name);
    }
    Workspace ws(dir.path(), pool, clock, ulsp::watch::make_native_watcher(dir.path()), GitEnv{});
    const auto expect_every_save = [&] {
        for (const auto& [name, hash] : saved) {
            const auto id = ws.files().find(name);
            ASSERT_TRUE(id) << name;
            EXPECT_EQ(ws.files().hash(*id), hash) << name;
        }
    };
    for (int round = 0; round < 100; ++round) {
        SCOPED_TRACE(round);
        // One alone, and then one behind two others: a feed that gives what is left of the save
        // before for all there is misses it.
        save(names[0]);
        ws.settle();
        expect_every_save();
        for (const auto name : names) {
            save(name);
        }
        ws.settle();
        expect_every_save();
    }
}

} // namespace
