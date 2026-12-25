// What a path says of the symbols in its file (index::test_path, index::path_flags).
#include "analysis/index/symbol_table.hpp"

#include <gtest/gtest.h>

#include <string>

namespace ulsp::analysis {
namespace {

// By a directory it is in, or by its own name: `latest/`, `Testing.java` and a `test` of no
// directory are no tests.
TEST(SymbolPath, IsATestsByADirectoryOrByItsName) {
    for (const std::string path :
         {"test/a.rb", "a/tests/b/c.py", "spec/a.rb", "web/__tests__/a.js", "pkg/testdata/a.go",
          "a.test.ts", "a.spec.tsx", "pkg/a_test.go", "a_spec.lua", "ATest.java", "src/ATests.cs",
          "ATest.gen.cs", "test_a.py", "pkg/test_a.py", "test_a"}) {
        EXPECT_TRUE(index::test_path(path)) << path;
        EXPECT_NE(index::path_flags(path) & index::symbol_flags::test, 0) << path;
    }
    for (const std::string path :
         {"", "a.c", "test", "tests", "latest/a.c", "src/contest/a.c", "src/tests.py",
          "Testing.java", "a_test", "pkg/a_test/b.go", "a.testing.ts", "attest.c", "test_a/b.c"}) {
        EXPECT_FALSE(index::test_path(path)) << path;
        EXPECT_EQ(index::path_flags(path) & index::symbol_flags::test, 0) << path;
    }
}

} // namespace
} // namespace ulsp::analysis
