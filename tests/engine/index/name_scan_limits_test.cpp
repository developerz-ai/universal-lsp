// What one scan for a name may cost, whatever the files hold: an answer waits for it.
// Without a limit the first two do not end within the time ctest gives them; what the
// second one finds says that the file was cut short.
#include "engine/index/read_places.hpp"
#include "engine/index/scan_progress.hpp"
#include "engine/watch/watcher.hpp"
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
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

// A name that is a common word takes more than one answer to look for.
TEST_F(NameUses, AScanAskedAgainGoesOnWhereItStopped) {
    Files files{{"app/box.py", "class Box:\n    def error(self):\n        return 1\n"}};
    for (int i = 0; i < 20; ++i) {
        files.emplace_back("app/f" + std::to_string(i) + ".py",
                           "def f(x):\n    error = 1\n    return error\n\n\n"
                           "def g(x):\n    return x.error\n\n\nHOOK = 'error'\n");
    }
    load(files);
    const auto box = node("Box.error");
    const auto all = indexer::unexplained_uses(*snap_, box, {.root = repo()});

    indexer::ScanProgress progress;
    indexer::NameUses uses;
    int calls = 0;
    do {
        const auto had = progress.files();
        uses = indexer::unexplained_uses(
            *snap_, box,
            {.root = repo(),
             .expired = [&] { return progress.files() >= had + 3; }, // the time of three files
             .progress = &progress});
        ASSERT_TRUE(uses.complete || progress.files() > had) << "after " << calls << " calls";
    } while (!uses.complete && ++calls < 50);
    EXPECT_GT(calls, 1);
    EXPECT_EQ(uses.unexplained, all.unexplained);
    EXPECT_EQ(uses.quoted, all.quoted);

    // Another question is not answered from this one's files, nor a file that changed.
    const auto stop_at_once = [] { return true; };
    EXPECT_FALSE(
        indexer::unexplained_uses(*snap_, node("app/f1.py:g"),
                                  {.root = repo(), .expired = stop_at_once, .progress = &progress})
            .complete);
    spit(repo() / "app/f3.py", "def f(box):\n    pass\n\n\nprint(Box().error)\n");
    const auto changed =
        indexer::unexplained_uses(*snap_, box, {.root = repo(), .progress = &progress});
    const auto file = snap_->file_index("app/f3.py").value();
    EXPECT_EQ(std::ranges::count(changed.unexplained, file, &indexer::NameUse::file), 1);
}

// A rename asks of a method and of what overrides it in one scan, which goes on as well.
TEST_F(NameUses, AScanOfAFamilyGoesOnWhereItStopped) {
    Files files{{"app/box.py", "class Box:\n    def error(self):\n        return 1\n\n\n"
                               "class Tin(Box):\n    def error(self):\n        return 2\n"}};
    for (int i = 0; i < 12; ++i) {
        files.emplace_back("app/f" + std::to_string(i) + ".py",
                           "def g(x):\n    return x.error\n\n\nHOOK = 'error'\n");
    }
    load(files);
    const std::vector<std::uint32_t> family{node("Box.error"), node("Tin.error")};
    const auto all = indexer::unexplained_uses(*snap_, family, {.root = repo(), .again = true});
    indexer::ScanProgress progress;
    std::vector<indexer::NameUses> uses;
    int calls = 0;
    do {
        const auto had = progress.files();
        uses = indexer::unexplained_uses(*snap_, family,
                                         {.root = repo(),
                                          .expired = [&] { return progress.files() >= had + 3; },
                                          .again = true,
                                          .progress = &progress});
        ASSERT_TRUE(uses.front().complete || progress.files() > had) << calls << " calls";
    } while (!uses.front().complete && ++calls < 50);
    EXPECT_GT(calls, 1);
    ASSERT_EQ(uses.size(), 2U);
    for (std::size_t i = 0; i < uses.size(); ++i) {
        EXPECT_FALSE(all[i].quoted.empty());
        EXPECT_EQ(uses[i].unexplained, all[i].unexplained);
        EXPECT_EQ(uses[i].quoted, all[i].quoted);
    }
}

// `map` asks for all that nothing uses at once, and in a large repository that is more than one
// answer too.
TEST_F(NameUses, AScanForManySymbolsGoesOnWhereItStopped) {
    Files files;
    for (int i = 0; i < 24; ++i) {
        const auto n = std::to_string(i);
        files.emplace_back("app/f" + n + ".py", "class Box" + n +
                                                    ":\n    def error(self):\n        return 1\n\n"
                                                    "    def idle" +
                                                    n +
                                                    "(self):\n        return 2\n\n\n"
                                                    "def g" +
                                                    n + "(x):\n    return x.late" +
                                                    std::to_string(i + 1) + "('late" + n +
                                                    "')\n\n\ndef late" + n + "():\n    pass\n");
    }
    files.emplace_back("app/z.py", "def z(x):\n    return x.error\n");
    load(files);
    std::vector<std::uint32_t> nodes;
    for (analysis::index::Row row = 0; row < snap_->symbols().size(); ++row) {
        nodes.push_back(snap_->row_node(row));
    }
    indexer::NameScan scan{.root = repo(), .limit = 1, .strings_count = true};
    const auto all = indexer::unexplained_uses(*snap_, nodes, scan);
    ASSERT_GT(std::ranges::count_if(all, [](const auto& uses) { return uses.more; }), 20);
    ASSERT_GT(std::ranges::count_if(all, [](const auto& uses) { return uses.none(); }), 20);

    indexer::ScanProgress progress;
    scan.progress = &progress;
    std::vector<indexer::NameUses> uses;
    int calls = 0;
    bool done = false;
    while (!done && ++calls < 50) {
        const auto had = progress.files();
        scan.expired = [&, had] { return progress.files() >= had + 3; }; // the time of three
        uses = indexer::unexplained_uses(*snap_, nodes, scan);
        done = std::ranges::all_of(uses, &indexer::NameUses::complete);
        ASSERT_TRUE(done || progress.files() > had) << "after " << calls << " calls";
    }
    EXPECT_GT(calls, 5);
    ASSERT_EQ(uses.size(), all.size());
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto name = snap_->symbols().qualified_name(snap_->graph().ref(nodes[i]).row);
        EXPECT_EQ(uses[i].unexplained, all[i].unexplained) << name;
        EXPECT_EQ(uses[i].quoted, all[i].quoted) << name;
        EXPECT_EQ(uses[i].more, all[i].more) << name;
        EXPECT_TRUE(uses[i].complete) << name;
    }
}

// The first use of a name ends the search for it, and the files after that were judged for the
// others alone. Gone from the file where it was, it is looked for in those again.
TEST_F(NameUses, AUseThatIsGoneIsLookedForInTheFilesAlreadyJudged) {
    load({{"app/a.py", ""},
          {"app/b.py", ""},
          {"app/box.py", "class Box:\n    def error(self):\n        return 1\n\n"
                         "    def idle(self):\n        return 2\n"},
          {"app/z.py", ""}});
    // Written since: no edge tells of a use the index has not seen.
    spit(repo() / "app/a.py", "def f(x):\n    return x.error\n");
    spit(repo() / "app/b.py", "def f(x):\n    return x.error\n");
    spit(repo() / "app/z.py", "def f(x):\n    return x.idle\n");
    const std::vector<std::uint32_t> nodes{node("Box.error"), node("Box.idle")};
    indexer::ScanProgress progress;
    indexer::NameScan scan{.root = repo(), .limit = 1, .progress = &progress};
    const auto path = [&](const indexer::NameUses& uses) {
        return uses.unexplained.empty() ? "" : snap_->files()[uses.unexplained[0].file]->path;
    };
    scan.expired = [&] { return progress.files() >= 3; };
    const auto cut = indexer::unexplained_uses(*snap_, nodes, scan);
    ASSERT_EQ(path(cut[0]), "app/a.py");
    ASSERT_FALSE(cut[1].complete);

    spit(repo() / "app/a.py", "def f(x):\n    return x\n");
    scan.expired = nullptr;
    const auto uses = indexer::unexplained_uses(*snap_, nodes, scan);
    EXPECT_EQ(path(uses[0]), "app/b.py");
    EXPECT_EQ(path(uses[1]), "app/z.py");
}

// A page is read for the names of a script and for a sheet's: what the one reading found is not
// the answer to the other, in the same scan or the next.
TEST_F(NameUses, APageIsKnownForEachOfItsLanguages) {
    load({{"web/desk.css", ".till { color: red; }\n"},
          {"web/desk.js", "function openDesk() {}\n"},
          {"web/page.html", "<div class=\"till\" onclick=\"openDesk()\"></div>\n"}});
    const std::vector<std::uint32_t> nodes{node("web/desk.css:till"), node("openDesk")};
    indexer::ScanProgress progress;
    const auto page = snap_->file_index("web/page.html").value();
    indexer::NameScan scan{.root = repo()};
    for (int asked = 0; asked < 3; ++asked) {
        const auto uses = indexer::unexplained_uses(*snap_, nodes, scan);
        scan.progress = &progress;
        for (const auto& each : uses) {
            EXPECT_EQ(std::ranges::count(each.unexplained, page, &indexer::NameUse::file) +
                          std::ranges::count(each.quoted, page, &indexer::NameUse::file),
                      1);
        }
    }
}

// Who asks only whether anything has the name is done with a string too.
TEST_F(NameUses, AStringEndsTheSearchForWhoCountsIt) {
    load({{"app/a.py", "def run():\n    pass\n\n\ndef idle():\n    pass\n"},
          {"app/b.py", "HOOKS = ['run']\n"},
          {"app/c.py", ""}});
    spit(repo() / "app/c.py", "def f(x):\n    return x.run\n"); // no edge tells of it
    const std::vector<std::uint32_t> nodes{node("run"), node("idle")};
    const auto asked = [&](bool strings_count) {
        return indexer::unexplained_uses(
            *snap_, nodes, {.root = repo(), .limit = 1, .strings_count = strings_count});
    };
    const auto counted = asked(true);
    EXPECT_EQ(counted[0].quoted.size(), 1U);
    EXPECT_TRUE(counted[0].unexplained.empty()) << "app/c.py was read for it";
    EXPECT_TRUE(counted[0].complete);
    EXPECT_TRUE(counted[1].complete);
    EXPECT_TRUE(counted[1].none() && counted[1].quoted.empty());
    EXPECT_EQ(asked(false)[0].unexplained.size(), 1U);
}

// A scan that leaves places out keeps nothing for one that wants them all.
TEST_F(NameUses, AScanThatLeavesPlacesOutIsNotGoneOnFrom) {
    load({{"app/box.py", "class Box:\n    def error(self):\n        return 1\n"},
          {"app/a.py", "HOOK = 'error'\nLATER = 'error'\n"}});
    const auto box = node("Box.error");
    const auto quoted = [&](const indexer::NameScan& scan) {
        const auto uses = indexer::unexplained_uses(*snap_, box, scan);
        EXPECT_EQ(uses.complete, scan.most_parsed != 0) << "a file nobody may parse is not judged";
        return uses.quoted.size();
    };
    const auto first = [](std::uint32_t, std::uint32_t begin) { return begin < 10; };
    indexer::ScanProgress progress;
    EXPECT_EQ(quoted({.root = repo(), .most_parsed = 0, .progress = &progress}), 0U);
    EXPECT_EQ(quoted({.root = repo(), .most_parsed = 0, .progress = &progress}), 0U);
    ASSERT_EQ(quoted({.root = repo()}), 2U);
    EXPECT_EQ(quoted({.root = repo(), .settled = first, .progress = &progress}), 1U);
    EXPECT_EQ(progress.files(), 0U);
    EXPECT_EQ(quoted({.root = repo(), .progress = &progress}), 2U);
}

// The limit ended the search for `error` in the middle of app/b.py. With fewer before it, what
// stands after that place counts, and nobody has judged it.
TEST_F(NameUses, AFileTheLimitCutShortIsJudgedAgainWhereFewerCameBefore) {
    const std::string one = "def f(x):\n    return x.error\n";
    load({{"app/a.py", ""},
          {"app/b.py", ""},
          {"app/box.py", "class Box:\n    def error(self):\n        return 1\n\n"
                         "    def idle(self):\n        return 2\n"},
          {"app/z.py", ""}});
    // Written since: no edge tells of a use the index has not seen.
    spit(repo() / "app/a.py", one);
    spit(repo() / "app/b.py", one + one + one);
    const std::vector<std::uint32_t> nodes{node("Box.error"), node("Box.idle")};
    indexer::ScanProgress progress;
    indexer::NameScan scan{.root = repo(), .limit = 3, .progress = &progress};
    const auto errors = [&] { return indexer::unexplained_uses(*snap_, nodes, scan).front(); };
    scan.expired = [&] { return progress.files() >= 3; };
    const auto cut = errors();
    ASSERT_EQ(cut.unexplained.size(), 3U);
    ASSERT_TRUE(cut.more);

    scan.expired = nullptr;
    spit(repo() / "app/a.py", "");
    const auto fewer = errors();
    EXPECT_EQ(fewer.unexplained.size(), 3U) << "all of app/b.py";
    EXPECT_TRUE(fewer.more);
    spit(repo() / "app/a.py", one + one);
    const auto more = errors();
    EXPECT_EQ(more.unexplained.size(), 3U) << "the limit, whatever is known of app/b.py";
    EXPECT_TRUE(more.more);
    scan.limit = 5;
    EXPECT_EQ(errors().unexplained.size(), 5U);
}

/// Says what the test wrote, as the kernel would.
class ToldWatcher final : public watch::Watcher {
public:
    explicit ToldWatcher(std::vector<std::string>& written) : written_(written) {}

    watch::AddResult add_directory(std::string_view /*dir*/) override {
        return watch::AddResult::ok;
    }

    void poll(std::chrono::milliseconds /*timeout*/, std::vector<watch::WatchEvent>& out) override {
        for (auto& path : written_) {
            out.push_back({watch::WatchEvent::Kind::path, std::move(path)});
        }
        written_.clear();
    }

private:
    std::vector<std::string>& written_;
};

// What a scan knows of places from before a save is what a process that knows none reads.
TEST_F(NameUses, APlaceKnownFromBeforeASaveChangesNoAnswer) {
    Files files{{"app/box.py", "class Box:\n    def run(self):\n        return 1\n"},
                {"web/page.vue", "<template><b @click=\"run\">run</b></template>\n"
                                 "<script>\nexport default { methods: { run() {} } }\n</script>\n"},
                {"web/run.ts", "export function run() {}\n"}};
    for (int i = 0; i < 6; ++i) {
        files.emplace_back("app/f" + std::to_string(i) + ".py",
                           "def f(run):\n    return run\n\n\ndef g(x):\n    return x.run\n");
    }
    load(files);
    std::vector<std::string> written;
    auto watched = options(scratch_.path() / "watched");
    watched.watcher = [&](const fs::path&) { return std::make_unique<ToldWatcher>(written); };
    index_ = open(std::move(watched));
    snap_ = index_->settle().snapshot;
    const std::vector<std::string> texts{
        "def f(x):\n    return x.run\n", "run = 1\n\n\ndef f():\n    return run\n",
        "def f(run):\n    # run\n    return 'run'\n", "from app.box import Box\nBox().run()\n"};
    for (std::size_t i = 0; i < texts.size(); ++i) {
        for (const auto* spec : {"Box.run", "web/run.ts:run"}) {
            (void)scan(spec);
        }
        const std::string path = "app/f" + std::to_string(i) + ".py";
        spit(repo() / path, texts[i]);
        written.push_back(path);
        index_->catch_up();
        snap_ = index_->settle().snapshot;
        const auto saved = snap_->file_index(path).value();
        ASSERT_EQ(snap_->files()[saved]->content, core::hash128(texts[i]));
        const auto fresh = open(options(scratch_.path() / ("fresh" + std::to_string(i))));
        const auto anew = fresh->settle().snapshot;
        ASSERT_NE(&anew->read_places(), &snap_->read_places());
        for (const auto* spec : {"Box.run", "web/run.ts:run"}) {
            const auto row = indexer::resolve_symbol(*anew, spec).at(0);
            const auto want = indexer::unexplained_uses(*anew, anew->row_node(row),
                                                        {.root = repo(), .again = true});
            const auto got = scan(spec);
            EXPECT_EQ(got.unexplained, want.unexplained) << spec << " after save " << i;
            EXPECT_EQ(got.quoted, want.quoted) << spec << " after save " << i;
            EXPECT_EQ(got.aliases, want.aliases) << spec << " after save " << i;
            EXPECT_TRUE(got.complete);
        }
    }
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

// The deadline passed: what is not read is doubtful. What the resolver proved needs no reading.
TEST_F(NameUses, AListedUseTheDeadlineLeavesUnreadIsInDoubt) {
    load({{"app/io.py", "def load(p): pass\n"},
          {"app/use.py", "import json\nfrom app import io\n\n\ndef f(h):\n    json.load(h)\n"
                         "    io.load(h)\n"}});
    const auto sites = [&](bool expired) {
        std::vector<std::string> out;
        for (const auto& site :
             indexer::settled_sites(*snap_, node("app/io.py:load"),
                                    {.root = repo(), .expired = [expired] { return expired; }})) {
            out.push_back(at(site.file, site.line) + (site.certain ? "" : "?"));
        }
        return out;
    };
    EXPECT_EQ(sites(false), (std::vector<std::string>{"app/use.py:7"}));
    EXPECT_EQ(sites(true), (std::vector<std::string>{"app/use.py:6?", "app/use.py:7"}));
}

} // namespace
} // namespace ulsp::test
