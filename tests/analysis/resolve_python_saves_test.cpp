// What a Python package has by a name hangs on the order of its statements, and who takes the name
// from it, or all it has, asks again when a save changes that: each statement put above and below
// each other one, against a fresh graph.
#include "one_save.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;

const std::string kRun = "def run():\n    return 1\n\n\n";

const std::vector<std::pair<std::string, std::string>> kStatements{
    {"nothing", "LIMIT = 3\n"},
    {"a definition", kRun},
    {"one that may not run", "if LIMIT:\n    def run():\n        return 1\n"},
    {"an import", "from .impl import run\n"},
    {"an import of a library", "from lib import run\n"},
    {"one that may fail", "try:\n    from lib import run\nexcept ImportError:\n    pass\n"},
    {"a module", "import pkg.impl as run\n"},
    {"a star", "from .whole import *\n"},
    {"a star that may not run", "if LIMIT:\n    from .whole import *\n"},
    {"a star without the name", "from .bare import *\n"},
    {"a library's star", "from lib import *\n"},
    {"a list of names", "__all__ = [\"run\"]\n"},
};

class PythonSaves : public testing::TestWithParam<std::size_t> {};

TEST_P(PythonSaves, LeaveWhatAFreshGraphSays) {
    const auto& [above, first] = kStatements[GetParam()];
    for (const auto start : {test::Start::extracted, test::Start::restored}) {
        test::Project files{
            {"pkg/__init__.py", first},
            {"pkg/impl.py", kRun},
            {"pkg/whole.py", kRun},
            {"pkg/bare.py", "LIMIT = 3\n"},
            {"pkg/run.py", "def open():\n    return 1\n"},
            {"use.py", "from pkg import run\n\n\ndef go():\n    run()\n    run.open()\n"},
            {"over.py", kRun + "from pkg import *\n\n\ndef go():\n    run()\n"},
            {"far.py", "from over import run\n\n\ndef go():\n    run()\n"}};
        test::ExtractedFiles extracted;
        auto graph = std::make_unique<graph::CodeGraph>(parse::LanguageRegistry::builtin());
        test::load(*graph, files, extracted);
        std::set<std::string> unlabelled;
        if (start == test::Start::restored) {
            graph = test::restored(*graph, files, extracted);
            for (const auto& [path, _] : files) {
                unlabelled.insert(path);
            }
        }
        const auto save = [&](const std::string& text) {
            files["pkg/__init__.py"] = text;
            test::feed(*graph, "pkg/__init__.py", text, extracted);
            for (const auto file : graph->settle()) {
                unlabelled.erase(std::string(graph->resolver().path(file)));
            }
            return test::differs(*graph, files, unlabelled, extracted);
        };
        for (const auto& [below, second] : kStatements) {
            EXPECT_EQ(save(first + second), "") << above << ", and now below it " << below;
            EXPECT_EQ(save(second + first), "") << below << " is now above " << above;
            EXPECT_EQ(save(second), "") << above << " is gone from below " << below;
            EXPECT_EQ(save(first), "") << above << " instead of " << below;
        }
    }
}

INSTANTIATE_TEST_SUITE_P(OfTwoStatements, PythonSaves, testing::Range<std::size_t>(0, 12));

} // namespace
