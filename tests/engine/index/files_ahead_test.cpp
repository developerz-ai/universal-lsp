// A scan tells the system of the files it reads next (index/files_ahead.hpp): that changes
// how long it waits, never what it answers, and touches nothing the scan itself would not.
#include "engine/core/mapped_file.hpp"
#include "index/files_ahead.hpp"
#include "name_uses_fixture.hpp"

#include <map>
#include <set>
#include <string>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

namespace ulsp::test {
namespace {

// More files than it tells of at once, of two languages: every use is found, each once.
TEST_F(NameUses, AScanOfMoreFilesThanAreToldOfAheadFindsEveryUse) {
    std::map<std::string, std::string> files{{"app/conf.py", "def run(): pass\n"}};
    // Past the 32 candidates a reference may have, so that no edge explains a use.
    for (int i = 0; i < 40; ++i) {
        files["many/m" + std::to_string(i) + ".py"] = "def run(): pass\n";
    }
    std::set<std::string> expected;
    for (int i = 0; i < 300; ++i) {
        const std::string name = "app/u" + std::to_string(i);
        files[name + ".py"] = "def f(x):\n    return x.run()\n";
        files[name + ".go"] = "package app\n";
        expected.insert(name + ".py:2");
    }
    load({files.begin(), files.end()});
    const auto uses =
        indexer::unexplained_uses(*snap_, node("app/conf.py:run"), {.root = repo(), .limit = 1000});
    std::set<std::string> found;
    for (const auto& use : uses.unexplained) {
        found.insert(at(use.file, use.line));
    }
    EXPECT_EQ(uses.unexplained.size(), 300U);
    EXPECT_EQ(found, expected);
    EXPECT_TRUE(uses.complete);
}

#if !defined(_WIN32)
TEST_F(NameUses, WhatTheReaderRefusesIsNotToldOfEither) {
    const auto root = scratch_.path() / "root";
    const auto outside = scratch_.path() / "outside";
    spit(root / "plain.py", "x = 1\n");
    spit(root / "dir/plain.py", "x = 1\n");
    spit(outside / "secret.py", "x = 1\n");
    fs::create_symlink(outside / "secret.py", root / "link.py");
    fs::create_symlink(root / "plain.py", root / "inside.py");
    fs::create_directory_symlink(outside, root / "linked");
    ASSERT_EQ(::mkfifo((root / "pipe.py").c_str(), 0600), 0);

    const indexer::FilesAhead ahead(root);
#if defined(__linux__)
    EXPECT_TRUE(ahead.fetch("plain.py"));
    EXPECT_TRUE(ahead.fetch("dir/plain.py"));
#endif
    for (const std::string path : {"link.py", "inside.py", "linked/secret.py", "pipe.py", "dir",
                                   "gone.py", "../outside/secret.py"}) {
        EXPECT_FALSE(core::MappedFile::read_source_beneath(root, path)) << path;
        EXPECT_FALSE(ahead.fetch(path)) << path;
    }
    EXPECT_FALSE(indexer::FilesAhead(scratch_.path() / "gone").fetch("plain.py"));
}
#endif

} // namespace
} // namespace ulsp::test
