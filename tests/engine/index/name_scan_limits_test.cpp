// What one scan for a name may cost, whatever the files hold: an answer waits for it.
// Without a limit the first two do not end within the time ctest gives them; what the
// second one finds says that the file was cut short.
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {
namespace {

std::string repeated(std::string_view unit, std::size_t times) {
    std::string out;
    for (std::size_t i = 0; i < times; ++i) {
        out += unit;
    }
    return out;
}

// `affected` asks for every symbol of a file at once.
TEST_F(NameUses, ManySymbolsOfOneNameAreNoCube) {
    load({{"app/many.py", repeated("def run(): pass\n", 1500)}});
    const auto rows = indexer::resolve_symbol(*snap_, "run");
    std::vector<std::uint32_t> nodes;
    for (const auto row : snap_->rows_of_file(0)) {
        nodes.push_back(snap_->row_node(row));
    }
    ASSERT_EQ(nodes.size(), 1500U);

    const auto uses = indexer::unexplained_uses(*snap_, nodes, {.root = repo(), .limit = 20});
    ASSERT_EQ(uses.size(), nodes.size());
    for (const auto& found : uses) {
        EXPECT_LE(found.unexplained.size(), 20U);
    }

    // Which definitions are one symbol is asked before any text is searched: in that time too.
    int polls = 0;
    const auto cut = indexer::unexplained_uses(
        *snap_, nodes, {.root = repo(), .limit = 20, .expired = [&] { return ++polls > 5; }});
    EXPECT_EQ(std::ranges::count(cut, false, &indexer::NameUses::complete),
              static_cast<std::ptrdiff_t>(nodes.size()));
    EXPECT_LE(polls, 2 * static_cast<int>(nodes.size()));
}

// Whether each type is declared again in the other copy, its text tells: that is one reading of
// a file, not one for each type, and the scan's own.
TEST_F(NameUses, TwoCopiesOfAHeaderAreReadOnceForAllTheirTypes) {
    std::string header;
    for (int i = 0; i < 40; ++i) {
        header += "struct T" + std::to_string(i) + " {\n  int a;\n};\n";
    }
    load({{"a/shop.h", header}, {"b/shop.h", header}});
    std::vector<std::uint32_t> nodes;
    for (int i = 0; i < 40; ++i) {
        nodes.push_back(node("a/shop.h:T" + std::to_string(i)));
    }
    std::map<std::string, int> read;
    const auto uses = indexer::unexplained_uses(
        *snap_, nodes,
        {.root = repo(), .buffer = [&](std::string_view path) -> std::optional<std::string> {
             ++read[std::string(path)];
             return std::nullopt;
         }});
    ASSERT_EQ(uses.size(), nodes.size());
    EXPECT_EQ(read, (std::map<std::string, int>{{"a/shop.h", 2}, {"b/shop.h", 2}}));
}

// A process that answers from its cache has compiled no query. Those an extraction runs took
// 200 ms of its first answer, which reads the scopes of a few files.
TEST_F(NameUses, APlaceIsReadWithoutTheQueriesOfAnExtraction) {
    load({{"app/conf.py", "def run():\n    return 1\n"},
          {"app/use.py", "def f(run):\n    # run\n    return run\n\n\nHOOK = 'run'\n"},
          {"app/load.py", "def g(plugin):\n    return plugin.run\n"}});
    const auto* python = snap_->languages().find("python");
    ASSERT_NE(python, nullptr);
    python->drop_queries();

    const auto uses = scan("app/conf.py:run");
    EXPECT_EQ(uses.quoted.size(), 1U) << "app/use.py was not read as syntax";
    EXPECT_FALSE(python->queries_compiled());
}

// Changed since it was indexed, to a text that does not parse in a minute.
TEST_F(NameUses, AFileThatTakesTooLongToReadHasUnexplainedUses) {
    load({{"src/run.cpp", "int run() { return 1; }\n"}, {"src/deep.cpp", "int a;\n"}});
    const std::string deep = "int b = run();\n" + repeated("def f():\n ", 20'000);

    const auto uses = indexer::unexplained_uses(
        *snap_, node("src/run.cpp:run"), {.root = repo(), .buffer = [&](std::string_view path) {
                                              return path == "src/deep.cpp" ? std::optional(deep)
                                                                            : std::nullopt;
                                          }});
    ASSERT_EQ(uses.unexplained.size(), 1U) << "nothing says that it is another's";
    EXPECT_EQ(at(uses.unexplained[0].file, uses.unexplained[0].line), "src/deep.cpp:1");
    EXPECT_EQ(uses.unexplained[0].code, "int b = run();");
    EXPECT_TRUE(uses.complete);
}

TEST_F(NameUses, AFileWhoseExtractionFailedHidesNoUse) {
    fs::remove_all(repo());
    spit(repo() / "app/conf.py", "LIMIT = 10\n");
    spit(repo() / "app/broken.py", "def f(LIMIT):\n    return LIMIT\n");
    auto o = options();
    o.extract_fault = [](const std::string& path) {
        if (path == "app/broken.py") {
            throw core::IoError("test", "no", "none");
        }
    };
    index_ = open(std::move(o));
    snap_ = index_->settle().snapshot;
    EXPECT_EQ(unexplained("app/conf.py:LIMIT"),
              (std::set<std::string>{"app/broken.py:1", "app/broken.py:2"}));
}

TEST_F(NameUses, TheDeadlineStopsAScanInsideAFile) {
    load({{"app/conf.py", "def run(): pass\n"},
          {"app/use.py", "import app\n" + repeated("app.conf.run\n", 200)}});
    int polls = 0;
    const auto uses = indexer::unexplained_uses(
        *snap_, node("app/conf.py:run"),
        {.root = repo(), .limit = 500, .expired = [&] { return ++polls > 10; }});
    EXPECT_FALSE(uses.complete);
    EXPECT_LE(polls, 12);
}

// Each file once, whether it was being searched, was still to be read, or imports the name.
TEST_F(NameUses, ACutScanCountsTheFilesItDidNotRead) {
    load({{"app/a.ts", "export default function run() {}\n"},
          {"app/b.ts", "import go from './a';\ngo();\n"},
          {"app/c.ts", "export const c = 1;\n"},
          {"app/d.py", "def d(): pass\n"}});
    std::set<std::size_t> unread;
    for (int stop = 0; stop < 40; ++stop) {
        int polls = 0;
        const auto uses = indexer::unexplained_uses(
            *snap_, node("app/a.ts:run"),
            {.root = repo(), .limit = 20, .expired = [&] { return ++polls > stop; }});
        EXPECT_EQ(uses.complete, uses.unread == 0) << "stopped at look " << stop;
        unread.insert(uses.unread);
    }
    EXPECT_EQ(unread, (std::set<std::size_t>{0, 1, 2, 3}));
}

// The deadline passed: what is not read is doubtful, not what its edge says.
TEST_F(NameUses, AListedUseTheDeadlineLeavesUnreadIsInDoubt) {
    load({{"app/io.py", "def load(p): pass\n"},
          {"app/use.py", "import json\nfrom app import io\n\n\ndef f(h):\n    json.load(h)\n"
                         "    io.load(h)\n"}});
    const auto certain = [&](bool expired) {
        std::size_t count = 0;
        for (const auto& site :
             indexer::settled_sites(*snap_, node("app/io.py:load"),
                                    {.root = repo(), .expired = [expired] { return expired; }})) {
            count += site.certain && !site.import ? 1U : 0U;
        }
        return count;
    };
    EXPECT_EQ(certain(false), 1U);
    EXPECT_EQ(certain(true), 0U);
}

} // namespace
} // namespace ulsp::test
