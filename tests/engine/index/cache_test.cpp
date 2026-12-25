// The engine cache's failure modes: a crash at every checkpoint step, a
// corrupt or foreign checkpoint, a plugin/grammar version bump. The rule
// under test: never a wrong answer — the previous checkpoint, or a rebuild.
#include "engine/cache/cold_block.hpp"
#include "engine/cache/column_codec.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/reference_sites.hpp"
#include "engine/index/symbol_diff.hpp"
#include "index_fixture.hpp"

#include <chrono>
#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <stdexcept>

namespace ulsp::test {
namespace {

using indexer::LoadReport;

struct SimulatedCrash : std::runtime_error {
    using std::runtime_error::runtime_error;
};

class CacheTest : public IndexFixture {
protected:
    /// Builds and checkpoints the fixture; returns its symbols listing.
    std::string first_checkpoint() {
        auto index = open();
        const auto report = index->settle();
        EXPECT_TRUE(index->checkpoint().has_value());
        return symbols(*report.snapshot);
    }
};

TEST_F(CacheTest, ACrashAtEveryCheckpointStepLeavesThePreviousCheckpointLoadable) {
    const std::string before = first_checkpoint();
    for (const std::string step : {"facts", "pack", "write", "write-half", "fsync", "rename"}) {
        SCOPED_TRACE(step);
        spit(repo() / "go/crash.go", "package main\n\nfunc crash_" + step.substr(0, 5) + "() {}\n");
        {
            auto o = options();
            o.checkpoint_fault = [&](std::string_view at) {
                if (at == step) {
                    throw SimulatedCrash(step);
                }
            };
            auto index = open(std::move(o));
            index->settle();
            EXPECT_THROW(index->checkpoint(), SimulatedCrash);
            // The destructor retries the shutdown checkpoint, which crashes the
            // same way (logged, not thrown): the disk still holds the old one.
        }
        fs::remove(repo() / "go/crash.go");
        auto reopened = open();
        reopened->load_answers();
        EXPECT_EQ(reopened->load_report().source, LoadReport::Source::own);
        EXPECT_TRUE(reopened->load_report().discarded.empty());
        EXPECT_EQ(symbols(*reopened->snapshot()), before);
        reopened->settle(); // the vanished crash.go is not in the old checkpoint either
    }
}

TEST_F(CacheTest, ACrashAfterRenameKeepsTheNewCheckpoint) {
    first_checkpoint();
    spit(repo() / "go/kept.go", "package main\n\nfunc kept() {}\n");
    {
        auto o = options();
        o.checkpoint_fault = [](std::string_view at) {
            if (at == "cleanup") {
                throw SimulatedCrash("cleanup");
            }
        };
        auto index = open(std::move(o));
        index->settle();
        EXPECT_THROW(index->checkpoint(), SimulatedCrash);
    }
    auto reopened = open();
    reopened->load_answers();
    EXPECT_EQ(indexer::resolve_symbol(*reopened->snapshot(), "kept").size(), 1U);
}

TEST_F(CacheTest, ACorruptCheckpointIsDiscardedWithAReasonAndRebuilt) {
    const std::string before = first_checkpoint();
    auto bytes = slurp(cache() / cache::index_file);
    // Not a 0: that is what is between two sections, and nobody reads it (UlixContainer).
    bytes.at(bytes.find_first_not_of('\0', bytes.size() / 2)) ^= 0x5a;
    spit(cache() / cache::index_file, bytes);

    auto index = open();
    EXPECT_EQ(index->load_report().source, LoadReport::Source::none);
    EXPECT_NE(index->load_report().discarded.find("checksum"), std::string::npos)
        << index->load_report().discarded;
    EXPECT_EQ(index->snapshot()->symbol_count(), 0U); // never the corrupt answer
    const auto report = index->settle();
    EXPECT_EQ(symbols(*report.snapshot), before);
}

TEST_F(CacheTest, AnOldCheckpointIsRejectedBeforeReadingRecords) {
    spit(repo() / "go.mod", "module example.org/workspace\n");
    const auto before = first_checkpoint();
    const auto index_path = cache() / cache::index_file;
    {
        const auto loaded = cache::load_checkpoint(cache(), {});
        bool has_go_config = false;
        bool has_python = false;
        for (const auto& record : loaded.state.records) {
            if (record->path == "go.mod") {
                EXPECT_TRUE(record->is_config());
                EXPECT_EQ(record->config, "module example.org/workspace\n");
                has_go_config = true;
            }
            if (!record->is_config() && record->extracted->summary().language == "python") {
                has_python = true;
            }
        }
        EXPECT_TRUE(has_go_config);
        EXPECT_TRUE(has_python);

        const auto file = cache::UlixFile::open(index_path);
        std::string scratch;
        cache::ByteReader records(cache::decode_cold_block(file.require(5, "RECORDS"), scratch),
                                  "RECORDS fixture");
        EXPECT_EQ(records.u8(), 1U);
        ASSERT_EQ(records.u32(), loaded.state.records.size());
        for (const auto& record : loaded.state.records) {
            EXPECT_EQ(records.str(), record->path);
            EXPECT_EQ(records.pod<core::Hash128>(), record->content);
            EXPECT_EQ(records.str(), record->language());
            EXPECT_EQ(records.u8(), record->is_config() ? 1U : 0U);
            if (record->is_config()) {
                EXPECT_EQ(records.str(), record->config);
            } else {
                EXPECT_EQ(records.pod<core::Hash128>(), record->extracted->key.content);
                EXPECT_EQ(records.u64(), record->extracted->key.extractor_version);
            }
            EXPECT_EQ(records.u64(), record->file_node);
            EXPECT_EQ(cache::columns::get_column<std::uint64_t>(records), record->def_nodes);
        }
        EXPECT_TRUE(records.done());
    }
    auto bytes = slurp(index_path);
    // Keep a valid checksum, so only the ULIX format rejects the checkpoint.
    const std::uint32_t version = 15;
    std::memcpy(bytes.data() + 8, &version, sizeof(version));
    constexpr std::size_t checksum = 32;
    const auto digest = core::hash64(std::string_view(bytes).substr(0, checksum));
    std::memcpy(bytes.data() + checksum, &digest, sizeof(digest));
    spit(index_path, bytes);

    auto index = open();
    index->load_answers();
    const auto& load = index->load_report();
    EXPECT_EQ(load.source, LoadReport::Source::none);
    EXPECT_NE(load.discarded.find("format 15, this binary reads"), std::string::npos)
        << load.discarded;
    EXPECT_EQ(symbols(*index->settle().snapshot), before);

    std::vector<std::pair<fs::path, std::string>> previous_parts;
    for (const auto& entry : fs::directory_iterator(cache())) {
        const auto name = entry.path().filename().string();
        if (name.starts_with("facts-") || name.starts_with("pack-")) {
            previous_parts.emplace_back(entry.path(), slurp(entry.path()));
        }
    }
    ASSERT_GE(previous_parts.size(), 2U);
    auto options_with_fault = options();
    options_with_fault.checkpoint_fault = [](std::string_view at) {
        if (at == "rename") {
            throw SimulatedCrash("rename");
        }
    };
    spit(repo() / "go/changed.go", "package main\n\nfunc changed() {}\n");
    auto upgrade = open(std::move(options_with_fault));
    upgrade->settle();
    EXPECT_THROW(upgrade->checkpoint(), SimulatedCrash);
    EXPECT_EQ(slurp(index_path), bytes);
    for (const auto& [part, original] : previous_parts) {
        EXPECT_TRUE(slurp(part) == original) << part;
    }
}

// Format 22 added a hash to every definition's digests (the shape that pairs
// a rename). A format 21 cache holds the same columns without it: read as 22,
// every digest after the first would be shifted. Every file of it says 21, and
// it is rebuilt from source, with shapes.
TEST_F(CacheTest, ACacheOfThePreviousFormatIsRebuiltNotMisread) {
    spit(repo() / "py/weigh.py", "def weigh_all(items):\n    total = 0\n"
                                 "    for item in items:\n        total += weigh(item)\n"
                                 "    return total\n");
    const auto before = first_checkpoint();
    const std::uint32_t previous = cache::ulix_format - 1;
    std::size_t stamped = 0;
    for (const auto& entry : fs::directory_iterator(cache())) {
        const auto ext = entry.path().extension();
        if (ext != ".ulix" && ext != ".ulf" && ext != ".ulp") {
            continue;
        }
        auto bytes = slurp(entry.path());
        std::memcpy(bytes.data() + 8, &previous, sizeof(previous));
        if (ext != ".ulp") { // a pack header has no checksum of its own
            constexpr std::size_t checksum = 32;
            const auto digest = core::hash64(std::string_view(bytes).substr(0, checksum));
            std::memcpy(bytes.data() + checksum, &digest, sizeof(digest));
        }
        spit(entry.path(), bytes);
        ++stamped;
    }
    ASSERT_GE(stamped, 3U) << "index.ulix, a facts segment and a pack";

    auto index = open();
    index->load_answers();
    EXPECT_EQ(index->load_report().source, LoadReport::Source::none);
    EXPECT_NE(index->load_report().discarded.find("format " + std::to_string(previous) +
                                                  ", this binary reads"),
              std::string::npos)
        << index->load_report().discarded;
    const auto snap = index->settle().snapshot;
    EXPECT_EQ(symbols(*snap), before);
    const auto file = snap->file_index("py/weigh.py");
    if (!file) {
        FAIL() << "py/weigh.py is not indexed";
    }
    const auto& digests = snap->files()[*file]->extracted->digests();
    ASSERT_EQ(digests.size(), 1U);
    EXPECT_NE(digests[0].shape, 0U) << "rebuilt by this binary, which hashes shapes";
}

TEST_F(CacheTest, ANodeEndBelowTheRecordsNodeIdsIsRebuiltWhenGoingLive) {
    const std::string before = first_checkpoint();
    {
        auto loaded = cache::load_checkpoint(cache(), {});
        loaded.state.meta.node_end = 2; // below every node id but the first
        loaded.state.keep_resolutions = true;
        loaded.state.keep_search = true;
        cache::write_checkpoint(cache(), std::move(loaded.state), {});
    }
    // Answers come from the checksummed read model: the graph is not built.
    auto index = open();
    index->load_answers();
    EXPECT_EQ(index->load_report().source, LoadReport::Source::own);
    EXPECT_EQ(symbols(*index->snapshot()), before);
    // Integrating a change rebuilds the graph: the node end is refused and the
    // graph built from the records, never trusted.
    spit(repo() / "go/later.go", "package main\n\nfunc later() {}\n");
    const auto report = index->settle();
    EXPECT_FALSE(report.apply.restored);
    EXPECT_TRUE(report.apply.materialized);
    ASSERT_FALSE(report.apply.problems.empty());
    EXPECT_NE(report.apply.problems.front().find("node"), std::string::npos)
        << report.apply.problems.front();
    EXPECT_EQ(indexer::resolve_symbol(*report.snapshot, "later").size(), 1U);
    auto fresh = open(options(scratch_.path() / "fresh"));
    EXPECT_EQ(edges(*report.snapshot), edges(*fresh->settle().snapshot));
}

TEST_F(CacheTest, ACheckpointOfAnotherRootIsNotUsed) {
    first_checkpoint();
    const fs::path other = scratch_.path() / "other";
    copy_tree(repo(), other);
    auto o = options();
    indexer::WorkspaceIndex index(other, std::move(o));
    EXPECT_EQ(index.load_report().source, LoadReport::Source::none);
    EXPECT_NE(index.load_report().discarded.find("not of"), std::string::npos);
}

TEST_F(CacheTest, APluginVersionBumpReExtractsOnlyThatLanguage) {
    first_checkpoint();
    // The same languages, with Python's rules changed: its extractor version moves.
    std::vector<analysis::parse::LanguageSpec> specs;
    for (const auto& language : registry_->languages()) {
        auto spec = language->spec();
        if (language->id() == "python") {
            spec.rules.facts_query += "\n; plugin 1.0.1\n"; // same meaning, new version
        }
        specs.push_back(std::move(spec));
    }
    const analysis::parse::LanguageRegistry bumped(std::move(specs));
    auto o = options();
    o.registry = analysis::parse::borrowed(bumped);
    auto index = open(std::move(o));
    index->load_answers();
    EXPECT_EQ(index->load_report().source, LoadReport::Source::own);
    EXPECT_EQ(index->load_report().invalidated_languages, std::vector<std::string>{"python"});
    EXPECT_EQ(index->load_report().stale_files, 4U); // pkg/{__init__,store,service}, tests/
    const auto report = index->settle();
    EXPECT_EQ(report.parsed, 4U);
    EXPECT_EQ(report.changed, 4U);
    EXPECT_EQ(indexer::resolve_symbol(*report.snapshot, "open_store").size(), 1U);
}

TEST_F(CacheTest, TheCacheDirectoryIsPrivate) {
    first_checkpoint();
#if !defined(_WIN32)
    const auto perms = fs::status(cache()).permissions();
    EXPECT_EQ(perms & (fs::perms::group_all | fs::perms::others_all), fs::perms::none);
#endif
    EXPECT_TRUE(fs::exists(cache() / cache::index_file));
}

TEST_F(CacheTest, NoGraphFileIsStoredAndAnOldOneIsRemoved) {
    spit(cache() / "graph-1.bin", "what a cache before ulix format 5 kept");
    first_checkpoint();
    for (const auto& entry : fs::directory_iterator(cache())) {
        EXPECT_FALSE(entry.path().filename().string().starts_with("graph-")) << entry.path();
    }
}

// A warm start answers from the mapped read model and search: no file's facts
// (references, imports, literals) leave the mapped segment until a consumer
// reads them — what kept a warm `ulsp search` at 0.5 s CPU and 600 MB on a
// 23k-file repository. Going live decodes them (the resolver reads every file).
TEST_F(CacheTest, NeitherAWarmSearchNorGoingLiveDecodesFileFacts) {
    first_checkpoint();
    auto warm = open();
    warm->load_answers();
    const auto snap = warm->snapshot();
    ASSERT_FALSE(indexer::search(*snap, "parseConfig", 5).empty());
    const auto decoded = [&] {
        std::size_t n = 0;
        for (const auto& record : warm->snapshot()->files()) {
            n += !record->is_config() && record->extracted->decoded() ? 1U : 0U;
        }
        return n;
    };
    EXPECT_EQ(decoded(), 0U);
    std::size_t sources = 0;
    for (const auto& record : snap->files()) {
        sources += record->is_config() ? 0U : 1U;
    }
    ASSERT_GT(sources, 0U);
    // The resolver holds each file's surface only (resolve::FactsSource).
    warm->prepare_live().wait();
    EXPECT_EQ(decoded(), 0U);
}

// Cache size regression guard (docs/engine/performance.md, ≤ 0.5× source):
// a first checkpoint of the polyglot fixture, by part. Deterministic for a
// build; pinned with headroom. A section that stores what another already
// holds, or a looser encoding, fails here before it shows on a corpus. To
// re-pin after a deliberate change: read the measured line, update, say why.
TEST_F(CacheTest, AFirstCheckpointStaysWithinItsSizeBudget) {
    // A time of its own for each file, as macOS gives them: Linux gives those written within
    // some milliseconds one and the same, which compresses to nothing.
    std::mt19937 random(1); // the same times everywhere
    const auto now = fs::last_write_time(repo());
    for (const auto& entry : fs::recursive_directory_iterator(repo())) {
        if (entry.is_regular_file()) {
            const std::chrono::nanoseconds before(random());
            fs::last_write_time(
                entry, now - std::chrono::duration_cast<fs::file_time_type::duration>(before));
        }
    }
    auto index = open();
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    const auto& w = index->last_written();
    std::printf("measured: facts %llu B, packs %llu B, index %llu B\n",
                static_cast<unsigned long long>(w.facts_bytes),
                static_cast<unsigned long long>(w.pack_bytes),
                static_cast<unsigned long long>(w.index_bytes));
    // 2592 B since format 30: a byte for each word of a file's code (code_words.hpp).
    // 2648 B since a test is a symbol by its title: the fixture has one more.
    // 2704 B since a key of an object written out is a use of the member (two in the fixture).
    EXPECT_LT(w.facts_bytes, 2'740U);
    // 3341 B with that symbol (3062 B before; any function more costs about 260 B).
    EXPECT_LT(w.pack_bytes, 3'380U);
    // 3'725 to 3'742 B beside the repository's directory, whose length is the machine's.
    EXPECT_LT(w.index_bytes, 3'760U + repo().string().size());
}

// FILES and RECORDS repeat every path, and RECORDS a content hash twice: a
// third of their size once compressed (0.64 MB of django's 22 MB cache).
TEST_F(CacheTest, TheFileTableAndRecordsAreStoredAsColdBlocks) {
    for (int i = 0; i < 40; ++i) {
        spit(repo() / ("go/pkg/handlers/handler_" + std::to_string(i) + ".go"),
             "package handlers\n\nfunc Handle" + std::to_string(i) + "() {}\n");
    }
    first_checkpoint();
    const auto file = cache::UlixFile::open(cache() / cache::index_file);
    for (const auto& [id, name] : {std::pair{3U, "FILES"}, std::pair{5U, "RECORDS"}}) {
        const auto stored = file.require(id, name);
        std::string scratch;
        const auto decoded = cache::decode_cold_block(stored, scratch);
        EXPECT_EQ(stored.front(), 1) << name << " is not a Zstandard frame";
        EXPECT_LT(stored.size() * 2, decoded.size()) << name;
    }
    auto reopened = open();
    reopened->load_answers();
    EXPECT_EQ(reopened->load_report().source, LoadReport::Source::own);
    EXPECT_EQ(indexer::resolve_symbol(*reopened->snapshot(), "Handle39").size(), 1U);
}

// The read model carries no body or signature hash: the symbol diff takes
// them from the file's digests, which a warm start leaves encoded.
TEST_F(CacheTest, ASymbolDiffAfterAWarmStartReadsTheHashesFromTheFilesDigests) {
    spit(repo() / "go/diffed.go", "package main\n\nfunc body_changes() int { return 1 }\n\n"
                                  "func signature_changes(a int) {}\n\nfunc stays() {}\n");
    first_checkpoint();
    auto index = open();
    index->load_answers();
    const auto before = index->snapshot();
    spit(repo() / "go/diffed.go", "package main\n\nfunc body_changes() int { return 2 }\n\n"
                                  "func signature_changes(a int, b int) {}\n\nfunc stays() {}\n");
    const auto after = index->settle().snapshot;
    std::map<std::string, std::string> changes;
    for (const auto& d : indexer::symbol_diff(*before, *after)) {
        changes.emplace(d.name, indexer::to_string(*d.change()));
    }
    EXPECT_EQ(changes, (std::map<std::string, std::string>{{"body_changes", "body"},
                                                           {"signature_changes", "signature"}}));
}

TEST_F(CacheTest, KeywordTargetsSurviveWarmLoadAndRefreshWhenTheCalleeChanges) {
    constexpr std::string_view caller = "import keyword_owner\nimport missing\n"
                                        "keyword_owner.f(tags=1)\nmissing.f(tags=2)\n";
    spit(repo() / "keyword_owner.py", "def f(tags): pass\n");
    spit(repo() / "keyword_caller.py", std::string(caller));
    first_checkpoint();

    auto warm = open();
    warm->load_answers();
    const auto old = warm->snapshot();
    const auto file = old->file_index("keyword_caller.py");
    ASSERT_TRUE(file.has_value());
    const auto& extracted = *old->files()[*file]->extracted;
    EXPECT_FALSE(extracted.decoded());
    const auto& refs = extracted.facts().refs;
    ASSERT_EQ(refs.keyword_labels.size(), 2U);
    const auto target = indexer::keyword_parameter(*old, *file, refs.keyword_labels[0]);
    ASSERT_TRUE(target.has_value());
    EXPECT_EQ(old->files()[target->file]->path, "keyword_owner.py");
    const auto& owner = old->files()[target->file]->extracted->facts();
    EXPECT_EQ(owner.str(owner.params.name[target->parameter]), "tags");
    EXPECT_FALSE(indexer::keyword_parameter(*old, *file, refs.keyword_labels[1]).has_value());

    spit(repo() / "keyword_owner.py", "def f(options): pass\n");
    const auto updated = warm->settle().snapshot;
    ASSERT_TRUE(updated->file_index("keyword_caller.py").has_value());
    EXPECT_FALSE(indexer::keyword_parameter(*updated, *updated->file_index("keyword_caller.py"),
                                            refs.keyword_labels[0])
                     .has_value());
    const auto before = indexer::keyword_parameter(*old, *file, refs.keyword_labels[0]);
    ASSERT_TRUE(before.has_value());
    EXPECT_EQ(before->file, target->file);
    EXPECT_EQ(before->parameter, target->parameter);
}

TEST_F(CacheTest, KeywordTargetsFollowAParameterThatMovesAfterWarmLoad) {
    spit(repo() / "keyword_owner.py", "def send(mode, retries): pass\n");
    spit(repo() / "keyword_caller.py", "from keyword_owner import send\nsend(mode=1)\n");
    first_checkpoint();

    auto warm = open();
    warm->load_answers();
    const auto bound = [](const indexer::IndexSnapshot& snap) -> std::string {
        const auto file = *snap.file_index("keyword_caller.py");
        const auto& refs = snap.files()[file]->extracted->facts().refs;
        const auto target = indexer::keyword_parameter(snap, file, refs.keyword_labels.at(0));
        if (!target) {
            return "";
        }
        const auto& owner = snap.files()[target->file]->extracted->facts();
        return std::string(owner.str(owner.params.name[target->parameter]));
    };
    EXPECT_EQ(bound(*warm->snapshot()), "mode");
    spit(repo() / "keyword_owner.py", "def send(retries, mode): pass\n");
    EXPECT_EQ(bound(*warm->settle().snapshot), "mode");
}

TEST_F(CacheTest, KeywordTargetsOutliveACommentSavedAfterAWarmLoad) {
    const std::string caller = "from keyword_owner import send\nsend(mode=1)\n";
    spit(repo() / "keyword_owner.py", "def send(mode): pass\n");
    spit(repo() / "keyword_caller.py", caller);
    first_checkpoint();

    const auto bound = [](const indexer::IndexSnapshot& snap) {
        const auto file = *snap.file_index("keyword_caller.py");
        const auto& refs = snap.files()[file]->extracted->facts().refs;
        return indexer::keyword_parameter(snap, file, refs.keyword_labels.at(0)).has_value();
    };
    {
        auto warm = open();
        warm->load_answers();
        ASSERT_TRUE(bound(*warm->snapshot()));
        spit(repo() / "keyword_caller.py", "# said\n" + caller);
        EXPECT_TRUE(bound(*warm->settle().snapshot));
        ASSERT_TRUE(warm->checkpoint().has_value());
    }
    auto again = open(); // and what the next start reads
    again->load_answers();
    EXPECT_TRUE(bound(*again->snapshot()));
}

} // namespace
} // namespace ulsp::test
