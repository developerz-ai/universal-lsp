// compile_commands.json as the tools of each system write it: whose command a file has, and in
// which directories that looks.
#include "analysis/resolve/project_config.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

// Only without its `..` does a path say whether it is in the workspace.
TEST(CompileCommands, APathThroughTheDirectoryAboveIsWhereItLeads) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("compile_commands.json", R"([
        {"directory": "/ws", "file": "a.c", "command": "cc -I/ws/../ws/inc -I/ws/../far -Ialt"},
        {"directory": "/far/../ws/build", "file": "../src/../b.c", "command": "cc -I../inc"},
        {"directory": "/ws/../far", "file": "../ws/c.c", "command": "cc -Iinc"}])"));
    using Dirs = std::vector<std::string>;
    EXPECT_EQ(config.include_dirs_for("a.c"), (Dirs{"inc", "/far", "alt"}));
    EXPECT_EQ(config.include_dirs_for("b.c"), (Dirs{"inc"}));
    EXPECT_EQ(config.include_dirs_for("c.c"), (Dirs{"/far/inc"}));
}

// `/ws2/src/a.c` is no `2/src/a.c` of `/ws`, nor is a file of elsewhere the workspace itself.
TEST(CompileCommands, ACommandForAFileOutsideOfTheWorkspaceIsOfNoneInIt) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("compile_commands.json", R"([
        {"directory": "/ws2", "file": "/ws2/src/a.c", "command": "cc -I/ws/inc"},
        {"directory": "/ws2", "file": "src/b.c", "command": "cc -I/ws/inc"},
        {"directory": "/ws", "file": "../far/c.c", "command": "cc -I/ws/inc"}])"));
    for (const char* file : {"2/src/a.c", "/src/a.c", "src/a.c", "src/b.c", "far/c.c", "c.c", ""}) {
        EXPECT_FALSE(config.compiled(file)) << file;
    }
    EXPECT_EQ(config.include_dirs_for("a.h"), std::vector<std::string>{"inc"});
}

// CMake writes `-I/ws/my\ inc`, and a list has each word as it is.
TEST(CompileCommands, ACommandIsReadAsAShellReadsIt) {
    ProjectConfig config("/ws");
    ASSERT_TRUE(config.set("compile_commands.json", R"([
        {"directory": "/ws", "file": "a.c",
         "command": "cc -Iinc\\ dir -DNAME=\\\"x\\ y\\\" \"-Ihdr\\\"s\" '-Ialt\\ dir' -Ilib"},
        {"directory": "/ws", "file": "b.c", "arguments": ["cc", "-Iinc\\ dir"]}])"));
    using Dirs = std::vector<std::string>;
    EXPECT_EQ(config.include_dirs_for("a.c"), (Dirs{"inc dir", "hdr\"s", "alt\\ dir", "lib"}));
    EXPECT_EQ(config.include_dirs_for("b.c"), (Dirs{"inc\\ dir"}));
}

TEST(CompileCommands, ACompileDatabaseOfWindowsNamesItsDrive) {
    ProjectConfig config(R"(C:\ws)");
    ASSERT_TRUE(config.set("build/compile_commands.json", R"([
        {"directory": "C:/ws/build", "file": "C:/ws/src/a.c",
         "command": "C:\\cc\\cl.exe -IC:\\ws\\inc -IC:\\ws\\build\\_deps\\kit -ID:\\sdk -I..\\lib"},
        {"directory": ".", "file": "b.c", "command": "cc -I../inc"}])"));
    using Dirs = std::vector<std::string>;
    EXPECT_EQ(config.include_dirs_for("src/a.c"),
              (Dirs{"inc", "build/_deps/kit", "/D:/sdk", "lib"}));
    EXPECT_EQ(config.include_dirs_for("build/b.c"), (Dirs{"inc"}));
}

} // namespace
} // namespace ulsp::analysis::resolve
