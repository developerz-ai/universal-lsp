// What the resolution of one import takes, however much a tsconfig or a package.json says: every
// `import 'react'` of a workspace copied all `paths` of its tsconfig, and a monorepo has hundreds.
#include "analysis/resolve/js_modules.hpp"
#include "analysis/resolve/project_config.hpp"
#include "analysis/resolve/types.hpp"
#include "counted_alloc.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <string_view>

namespace {

using namespace ulsp;
using analysis::resolve::ProjectConfig;

/// `count` entries, `"@acme/lib-7": <value>`, of a JSON object.
std::string entries(int count, std::string_view value) {
    std::string out;
    for (int i = 0; i < count; ++i) {
        out += (i == 0 ? "" : ", ") + std::string("\"@acme/lib-") + std::to_string(i) +
               "\": " + std::string(value);
    }
    return out;
}

perf::Allocations of_an_import(int paths) {
    ProjectConfig config("/ws");
    EXPECT_TRUE(config.set("base/tsconfig.json", R"({"compilerOptions": {"paths": {)" +
                                                     entries(paths, R"(["libs/index.ts"])") +
                                                     "}}}"));
    EXPECT_TRUE(config.set("tsconfig.json", R"({"extends": "./base/tsconfig.json"})"));
    const auto nothing = [](std::string_view) {
        return std::optional<analysis::resolve::FileId>{};
    };
    return perf::count_allocations([&] {
        EXPECT_TRUE(analysis::resolve::js_module("src/a.ts", "react", nothing, &config).external);
    });
}

TEST(EngineImportAllocations, AreNoneForEachPathOfTheTsconfig) {
    EXPECT_EQ(of_an_import(1000), of_an_import(1));
}

} // namespace
