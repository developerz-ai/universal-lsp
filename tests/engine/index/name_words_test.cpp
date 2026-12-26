// Which files a scan for a name opens: those whose code may have it (analysis/extract/
// code_words.hpp). A file left closed is one where the scan would have found nothing.
#include "analysis/extract/code_words.hpp"
#include "engine/core/arena.hpp"
#include "engine/index/read_places.hpp"
#include "index/known_words.hpp"
#include "index/name_syntax.hpp"
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {
namespace {

constexpr std::string_view samples = ULSP_PLUGIN_SAMPLES;

/// The text of a file that uses `run`, as long as every other one here.
std::string of_one_size(std::string text) {
    text.resize(80, '\n');
    return text;
}

const std::string a_use = of_one_size("def late(plugin):\n    return plugin.run\n");
/// One the index has not seen: an edge may explain the other.
const std::string new_use = of_one_size("\n\ndef later(plugin):\n    return plugin.run\n");

class NameWords : public NameUses {
protected:
    /// Forty files, one of which uses `run` and one of which speaks of it.
    void load_forty() {
        Files files{{"app/conf.py", of_one_size("def run():\n    return 1\n")},
                    {"app/use.py", a_use},
                    {"app/talk.py", of_one_size("def g():\n    \"\"\"Not a run.\"\"\"  # run\n")}};
        for (int i = 0; i < 40; ++i) {
            files.emplace_back("many/m" + std::to_string(i) + ".py",
                               of_one_size("def f" + std::to_string(i) + "():\n    return 1\n"));
        }
        load(files);
        ASSERT_TRUE(snap_->status().reconciled);
        ASSERT_EQ(snap_->status().pending, 0U);
    }

    /// Where a scan for `run` finds a use that no edge explains, by file.
    std::set<std::string> used_in(const indexer::NameScan& scan) const {
        std::set<std::string> out;
        const auto uses = indexer::unexplained_uses(*snap_, node("app/conf.py:run"), scan);
        EXPECT_TRUE(uses.complete);
        for (const auto& use : uses.unexplained) {
            out.insert(snap_->files()[use.file]->path);
        }
        return out;
    }

    /// The files such a scan opens: which, its filter says, and how many, the scan itself.
    std::set<std::string> opened_by(const indexer::NameScan& scan) const {
        std::set<std::string> opened;
        indexer::KnownWords known(*snap_, scan, {"run"});
        for (std::uint32_t file = 0; file < snap_->files().size(); ++file) {
            if (known.may_have_one(file)) {
                opened.insert(snap_->files()[file]->path);
            }
        }
        EXPECT_EQ(opened_for("app/conf.py:run", scan), opened.size());
        return opened;
    }
};

TEST_F(NameWords, OnlyTheFilesThatMayHaveItAreOpened) {
    load_forty();
    const auto opened = opened_by({.root = repo(), .limit = 50, .indexed_words = true});
    EXPECT_TRUE(opened.contains("app/use.py"));
    EXPECT_FALSE(opened.contains("app/talk.py")) << "nothing said of it is a use";
    EXPECT_LE(opened.size(), 5U) << "2 of 43 files have it, and 1 in 50 is opened for nothing";
}

// What a new process answers from: the cache, without having read a file.
TEST_F(NameWords, AWarmStartLeavesThemClosedToo) {
    load_forty();
    const indexer::NameScan scan{.root = repo(), .limit = 50, .indexed_words = true};
    index_->checkpoint();
    index_ = open();
    index_->load_answers();
    index_->reconcile();
    snap_ = index_->snapshot();
    ASSERT_EQ(snap_->files().size(), 43U);
    EXPECT_LE(opened_by(scan).size(), 5U) << "reconciled last";
    index_ = open();
    index_->reconcile();
    index_->load_answers();
    snap_ = index_->snapshot();
    EXPECT_LE(opened_by(scan).size(), 5U) << "loaded last";
}

// An agent asks between two saves, and `ulsp` after an edit nobody took in: one file is not known,
// and the others are.
TEST_F(NameWords, APendingFileIsOpenedAndNotAllOfThem) {
    load_forty();
    index_->checkpoint();
    spit(repo() / "many/m7.py", of_one_size("def other():\n    return 2\n"));
    index_ = open();
    index_->load_answers();
    index_->reconcile();
    snap_ = index_->snapshot();
    ASSERT_EQ(snap_->status().pending, 1U);
    const auto opened = opened_by({.root = repo(), .limit = 50, .indexed_words = true});
    EXPECT_TRUE(opened.contains("app/use.py"));
    EXPECT_TRUE(opened.contains("many/m7.py"));
    EXPECT_LE(opened.size(), 6U);
}

// What is written on the strength of the answer rests on no stat.
TEST_F(NameWords, WhoWritesReadsEveryFile) {
    load_forty();
    EXPECT_EQ(opened_by({.root = repo(), .limit = 50}).size(), 43U);
}

// The index says that it knows the disk, and nothing is pending: the watcher has not told of
// the save yet, or never will.
TEST_F(NameWords, ASaveNobodyToldOfIsRead) {
    load_forty();
    const indexer::NameScan scan{.root = repo(), .limit = 50, .indexed_words = true};
    ASSERT_EQ(used_in(scan), std::set<std::string>{});
    spit(repo() / "many/m7.py", new_use);
    EXPECT_EQ(used_in(scan), std::set<std::string>{"many/m7.py"});
}

// `mv`, or a directory put back.
TEST_F(NameWords, AnotherFileInItsPlaceAsOldAndAsLongIsRead) {
    load_forty();
    const auto written = fs::last_write_time(repo() / "many/m8.py");
    spit(scratch_.path() / "elsewhere.py", new_use);
    fs::last_write_time(scratch_.path() / "elsewhere.py", written);
    fs::rename(scratch_.path() / "elsewhere.py", repo() / "many/m8.py");
    const indexer::NameScan scan{.root = repo(), .limit = 50, .indexed_words = true};
    EXPECT_EQ(used_in(scan), std::set<std::string>{"many/m8.py"});
}

// Changed so shortly before it was indexed that a later save could look the same.
TEST_F(NameWords, AFileWhoseStatProvesNothingIsRead) {
    load_forty();
    const auto file = repo() / "many/m9.py";
    fs::last_write_time(file, fs::file_time_type::clock::now() + std::chrono::hours{1});
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto opened = opened_by({.root = repo(), .limit = 50, .indexed_words = true});
    EXPECT_TRUE(opened.contains("many/m9.py"));
    EXPECT_LE(opened.size(), 6U) << "and of the others it does";
}

// `map` asks for thousands of names, and nearly every file has one of them somewhere: each was
// parsed to be told that a comment is one. Two thirds of the places that VS Code's were parsed for.
TEST_F(NameWords, AFileThatSpeaksOfANameIsNotParsedForIt) {
    constexpr int names = 300; // more than it is worth asking each file about before it is opened
    Files files;
    std::string all;
    for (int i = 0; i < names; ++i) {
        const auto n = std::to_string(i);
        all += "def job" + n + "():\n    return 1\n\n\n";
        files.emplace_back("said/s" + n + ".py", "def f" + n + "():\n    \"\"\"Not job" + n +
                                                     ".\"\"\"  # job" + n + "\n");
    }
    files.emplace_back("app/jobs.py", all);
    files.emplace_back("app/use.py", "def g(job7):\n    return job7\n");
    load(files);
    std::vector<std::uint32_t> nodes;
    for (int i = 0; i < names; ++i) {
        nodes.push_back(node("job" + std::to_string(i)));
    }
    const auto parsed_for = [&](const indexer::NameScan& scan) {
        const auto before = snap_->read_places().parses();
        const auto uses = indexer::unexplained_uses(*snap_, nodes, scan);
        EXPECT_TRUE(std::ranges::all_of(
            uses, [](const auto& each) { return each.none() && each.complete; }));
        return snap_->read_places().parses() - before;
    };
    // `app/use.py`, and a few whose words say "maybe" (code_words.hpp).
    const auto parsed = parsed_for({.root = repo(), .limit = 1, .indexed_words = true});
    EXPECT_GE(parsed, 1U);
    EXPECT_LE(parsed, static_cast<std::uint64_t>(names) / 6);
    // Who writes takes nobody's word for it: now every other file is read as well.
    EXPECT_EQ(parsed_for({.root = repo(), .limit = 1}) + parsed,
              static_cast<std::uint64_t>(names) + 1);
}

TEST_F(NameWords, AnEditorsBufferIsReadAndNotTheDisk) {
    load_forty();
    const indexer::NameScan scan{.root = repo(),
                                 .limit = 50,
                                 .buffer = [](std::string_view path) -> std::optional<std::string> {
                                     return path == "many/m7.py" ? std::optional(new_use)
                                                                 : std::nullopt;
                                 },
                                 .indexed_words = true};
    EXPECT_EQ(used_in(scan), std::set<std::string>{"many/m7.py"});
}

/// Every sample of a plugin.
class NameWordsOf : public testing::TestWithParam<std::string> {};

TEST_P(NameWordsOf, LeaveOutOnlyWhatIsSaid) {
    const auto& registry = analysis::parse::LanguageRegistry::builtin();
    std::size_t left_out = 0;
    for (const auto& entry : fs::directory_iterator(fs::path(samples) / GetParam())) {
        const auto path = entry.path().string();
        const std::string text = slurp(entry.path());
        const auto* language = registry.detect(path, text);
        if (!entry.is_regular_file() || path.ends_with(".golden") || language == nullptr) {
            continue;
        }
        const core::ArenaScope scope;
        std::string words;
        auto facts = analysis::extract::extract_file_facts(*language, text,
                                                           {.registry = &registry,
                                                            .stop = {},
                                                            .scratch = scope.resource(),
                                                            .skip = {},
                                                            .words = &words});
        ASSERT_TRUE(facts.has_value()) << path;
        indexer::ReadPlaces places;
        indexer::NameSyntax syntax(places, path, *language, registry, text, core::hash128(text),
                                   facts.value(), {});
        for (std::uint32_t i = 0; i < text.size();) {
            const std::uint32_t begin = i;
            while (i < text.size() && indexer::name_byte(text[i])) {
                ++i;
            }
            if (i == begin) {
                ++i;
                continue;
            }
            const auto word = std::string_view(text).substr(begin, i - begin);
            if (!analysis::extract::may_have(words, word)) {
                ++left_out;
                EXPECT_EQ(syntax.at(begin, i).kind, indexer::NamePlace::Kind::text)
                    << path << ": '" << word << "' at byte " << begin;
            }
        }
    }
    RecordProperty("left_out", static_cast<int>(left_out));
}

std::vector<std::string> languages() {
    std::vector<std::string> out;
    for (const auto& entry : fs::directory_iterator(fs::path(samples))) {
        if (entry.is_directory() && entry.path().filename() != "kinds") {
            out.push_back(entry.path().filename().string());
        }
    }
    std::ranges::sort(out);
    return out;
}

INSTANTIATE_TEST_SUITE_P(Languages, NameWordsOf, testing::ValuesIn(languages()),
                         [](const auto& test) { return test.param; });

} // namespace
} // namespace ulsp::test
