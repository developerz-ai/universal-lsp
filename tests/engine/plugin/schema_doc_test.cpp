// docs/plugins/schema.md is generated from the schema table (schema.cpp); this
// is its --check. On drift, regenerate:
//   ULSP_REGENERATE=1 ctest --preset dev -R engine_plugin_schema_doc
#include "engine/plugin/schema.hpp"

#include <gtest/gtest.h>

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

namespace ulsp::plugin {
namespace {

TEST(EnginePluginSchemaDoc, MatchesTheSchemaTable) {
    const std::string path = ULSP_SCHEMA_DOC;
    const std::string rendered = render_schema_markdown();
    const char* regenerate = std::getenv("ULSP_REGENERATE");
    if (regenerate != nullptr && std::string(regenerate) == "1") {
        std::ofstream(path, std::ios::binary) << rendered;
    }
    std::ifstream in(path, std::ios::binary);
    ASSERT_TRUE(in) << path << " is missing; run with ULSP_REGENERATE=1 to write it";
    std::stringstream text;
    text << in.rdbuf();
    EXPECT_EQ(text.str(), rendered)
        << path << " is stale; regenerate: ULSP_REGENERATE=1 ctest --preset dev -R "
        << "engine_plugin_schema_doc";
}

} // namespace
} // namespace ulsp::plugin
