// The engine cache's failure modes: a crash at every checkpoint step, a
// corrupt or foreign checkpoint, a plugin/grammar version bump. The rule
// under test: never a wrong answer — the previous checkpoint, or a rebuild.
#include "../workspace/fake_watcher.hpp"
#include "engine/cache/facts_codec.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/reference_sites.hpp"
#include "index_fixture.hpp"

#include <cstring>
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

TEST(FactsCodec, PreservesNamespaceDirectiveSpans) {
    analysis::extract::FileFacts facts;
    facts.language = "cpp";
    facts.strings = "libStore";
    facts.namespace_directives.name.push_back({0, 3});
    facts.namespace_directives.statement.push_back({2, 22});
    facts.namespace_directives.scope.push_back({0, 40});
    facts.namespace_directives.signature_types.push_back(0);
    facts.refs.context.push_back(analysis::extract::RefContext::type);
    facts.refs.name.push_back({3, 5});
    facts.refs.range.push_back({.bytes = {28, 33}});
    facts.refs.enclosing.push_back(analysis::extract::kNone);
    facts.refs.receiver.emplace_back();
    facts.refs.receiver_is_path.push_back(0);
    facts.refs.receiver_type.emplace_back();
    facts.refs.receiver_via.push_back(analysis::extract::TypeVia::none);
    const indexer::Extracted extracted({}, std::move(facts), {});

    cache::ByteWriter writer;
    cache::encode_extracted(writer, extracted);
    const auto bytes = writer.take();
    cache::ByteReader reader(bytes, "namespace directive fixture");
    const auto decoded = cache::decode_extracted(reader);
    const auto& restored = decoded->facts();
    ASSERT_EQ(restored.namespace_directives.size(), 1U);
    EXPECT_EQ(restored.str(restored.namespace_directives.name[0]), "lib");
    EXPECT_EQ(restored.namespace_directives.statement,
              extracted.facts().namespace_directives.statement);
    EXPECT_EQ(restored.namespace_directives.scope, extracted.facts().namespace_directives.scope);
    EXPECT_EQ(restored.namespace_directives.signature_types,
              extracted.facts().namespace_directives.signature_types);
}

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
    bytes[bytes.size() / 2] = static_cast<char>(bytes[bytes.size() / 2] ^ 0x5a);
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
    }
    auto bytes = slurp(index_path);
    // Keep a valid checksum, so only the ULIX format rejects the checkpoint.
    const std::uint32_t version = cache::ulix_format - 1;
    std::memcpy(bytes.data() + 8, &version, sizeof(version));
    constexpr std::size_t checksum = 32;
    const auto digest = core::hash64(std::string_view(bytes).substr(0, checksum));
    std::memcpy(bytes.data() + checksum, &digest, sizeof(digest));
    spit(index_path, bytes);

    auto index = open();
    index->load_answers();
    const auto& load = index->load_report();
    EXPECT_EQ(load.source, LoadReport::Source::none);
    EXPECT_NE(load.discarded.find("this binary reads"), std::string::npos) << load.discarded;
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
    o.registry = &bumped;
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
    auto index = open();
    index->settle();
    ASSERT_TRUE(index->checkpoint().has_value());
    const auto& w = index->last_written();
    std::printf("measured: facts %llu B, packs %llu B, index %llu B\n",
                static_cast<unsigned long long>(w.facts_bytes),
                static_cast<unsigned long long>(w.pack_bytes),
                static_cast<unsigned long long>(w.index_bytes));
    EXPECT_LT(w.facts_bytes, 2'650U);
    EXPECT_LT(w.pack_bytes, 5'300U);
    EXPECT_LT(w.index_bytes, 4'550U);
}

TEST_F(CacheTest, NamespaceImportsKeepTheirScopesInAResidentSurface) {
    constexpr std::string_view csharp = "namespace One { using T = Shapes.Circle; "
                                        "class First { T Make() => new T(); } } "
                                        "namespace Two { using T = Shapes.Square; "
                                        "class Second { T Make() => new T(); } }";
    spit(repo() / "shapes.cs", "namespace Shapes { class Circle {} class Square {} }");
    spit(repo() / "program.cs", std::string(csharp));
    spit(repo() / "program.php",
         "<?php namespace One { use Shapes\\Circle as T; function make() { new T(); } }");
    std::string expected;
    {
        auto cold = open();
        expected = edges(*cold->settle().snapshot);
        EXPECT_NE(expected.find(" -instantiates-> shapes.cs:Shapes.Circle"), std::string::npos);
        EXPECT_NE(expected.find(" -instantiates-> shapes.cs:Shapes.Square"), std::string::npos);
        ASSERT_TRUE(cold->checkpoint().has_value());
    }

    auto warm = open();
    warm->load_answers();
    const auto restored = warm->snapshot();
    EXPECT_EQ(edges(*restored), expected);
    for (const auto* path : {"program.cs", "program.php"}) {
        SCOPED_TRACE(path);
        const auto file = restored->file_index(path);
        ASSERT_TRUE(file.has_value());
        const auto& extracted = *restored->files()[*file]->extracted;
        const auto& surface = extracted.surface();
        const auto full = extracted.full();
        ASSERT_FALSE(full->defs.range.empty());
        ASSERT_FALSE(full->imports.range.empty());
        ASSERT_EQ(surface.defs.range.size(), full->defs.range.size());
        ASSERT_EQ(surface.imports.range.size(), full->imports.range.size());
        EXPECT_EQ(surface.defs.range.front().bytes, full->defs.range.front().bytes);
        EXPECT_EQ(surface.imports.range.front().bytes, full->imports.range.front().bytes);
        EXPECT_TRUE(surface.defs.name_range.empty());
        EXPECT_FALSE(extracted.decoded());
    }

    warm->prepare_live().wait();
    spit(repo() / "program.cs", std::string(csharp) + "\n// Updated description\n");
    const auto updated = warm->settle();
    EXPECT_EQ(updated.changed, 1U);
    EXPECT_EQ(edges(*updated.snapshot), expected);
}

TEST_F(CacheTest, MappedStringsSharePrefixAndSuffixBytesWithoutChangingIds) {
    spit(repo() / "aliases.py", "def warmed_prefix(): pass\n"
                                "def warmed_prefix_long(): pass\n"
                                "def warmed_suffix(): pass\n"
                                "def longer_warmed_suffix(): pass\n");
    auto cold = open();
    const auto original = cold->settle().snapshot;
    ASSERT_TRUE(cold->checkpoint().has_value());
    auto warm = open();
    warm->load_answers();
    const auto adopted = warm->snapshot();
    const auto sid = [](const indexer::IndexSnapshot& snap, std::string_view name) {
        const auto rows = indexer::resolve_symbol(snap, name);
        EXPECT_EQ(rows.size(), 1U);
        return snap.symbols().name_sid[rows.at(0)];
    };
    const auto value = [&](std::string_view name) {
        const auto id = sid(*adopted, name);
        EXPECT_EQ(id, sid(*original, name));
        const auto bytes = adopted->symbols().strings().str(id);
        EXPECT_EQ(bytes, name);
        return bytes;
    };
    const auto prefix = value("warmed_prefix");
    const auto longer_prefix = value("warmed_prefix_long");
    EXPECT_EQ(static_cast<const void*>(prefix.data()),
              static_cast<const void*>(longer_prefix.data()));
    const auto suffix = value("warmed_suffix");
    const auto longer_suffix = value("longer_warmed_suffix");
    EXPECT_EQ(
        static_cast<const void*>(suffix.data()),
        static_cast<const void*>(longer_suffix.data() + longer_suffix.size() - suffix.size()));
    EXPECT_EQ(adopted->symbols().strings().memory_bytes(), 0U);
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
    EXPECT_EQ(extracted.surface().refs.keyword_labels.capacity(), 0U);
    EXPECT_EQ(extracted.surface().refs.keyword_calls.capacity(), 0U);
    const auto& refs = extracted.facts().refs;
    ASSERT_EQ(refs.keyword_labels.size(), 2U);
    const auto target = indexer::keyword_parameter(*old, *file, refs.keyword_labels[0]);
    ASSERT_NE(target, indexer::kNoIndex);
    EXPECT_EQ(old->symbols().qualified_name(target), "f.tags");
    EXPECT_EQ(indexer::keyword_parameter(*old, *file, refs.keyword_labels[1]), indexer::kNoIndex);

    spit(repo() / "keyword_owner.py", "def f(options): pass\n");
    const auto updated = warm->settle().snapshot;
    ASSERT_TRUE(updated->file_index("keyword_caller.py").has_value());
    EXPECT_EQ(indexer::keyword_parameter(*updated, *updated->file_index("keyword_caller.py"),
                                         refs.keyword_labels[0]),
              indexer::kNoIndex);
    EXPECT_EQ(indexer::keyword_parameter(*old, *file, refs.keyword_labels[0]), target);
}

TEST_F(CacheTest, WarmNamesDropAndRestoreCandidatesInUnchangedCallers) {
    constexpr std::string_view function = "def shared_name(): pass\n";
    spit(repo() / "a.py", std::string(function));
    spit(repo() / "b.py", std::string(function));
    spit(repo() / "caller.py", "def run():\n    shared_name()\n");
    first_checkpoint();

    FakeKernel kernel;
    auto opts = options();
    opts.watcher = [&kernel](const fs::path&) { return fake_watcher(kernel); };
    auto warm = open(std::move(opts));
    warm->prepare_live().wait();
    const auto original = warm->settle().snapshot;
    const auto initial = edges(*original);
    EXPECT_NE(initial.find("caller.py:run -calls_candidate-> a.py:shared_name"), std::string::npos);
    EXPECT_NE(initial.find("caller.py:run -calls_candidate-> b.py:shared_name"), std::string::npos);

    spit(repo() / "a.py", "def replaced_name(): pass\n");
    kernel.path("a.py");
    const auto replaced = warm->settle();
    ASSERT_EQ(replaced.changed, 1U);
    const auto updated = edges(*replaced.snapshot);
    EXPECT_NE(updated.find("caller.py:run -calls-> b.py:shared_name"), std::string::npos)
        << updated;
    EXPECT_EQ(updated.find("caller.py:run -calls_candidate-> a.py:shared_name"), std::string::npos)
        << updated;
    EXPECT_EQ(edges(*original), initial);

    spit(repo() / "a.py", std::string(function));
    kernel.path("a.py");
    const auto restored = warm->settle();
    ASSERT_EQ(restored.changed, 1U);
    EXPECT_EQ(edges(*restored.snapshot), initial);
}

TEST(EngineCacheLocation, IsKeyedByRealpathUnderXdgCacheHome) {
    const TempDir dir;
    const fs::path root = dir.path() / "ws";
    fs::create_directories(root);
    fs::create_directory_symlink(root, dir.path() / "link");
    const cache::CacheEnv env{(dir.path() / "xdg").string(), "/home/someone", std::nullopt};
    const auto a = cache::cache_dir_for(root, env);
    EXPECT_EQ(a, cache::cache_dir_for(dir.path() / "link", env)); // one realpath, one cache
    EXPECT_EQ(a.parent_path(), dir.path() / "xdg" / "ulsp");
    EXPECT_EQ(a.filename().string().size(), 16U);
    const cache::CacheEnv home_only{std::nullopt, "/home/someone", std::nullopt};
    EXPECT_EQ(cache::cache_dir_for(root, home_only).parent_path(),
              fs::path("/home/someone/.cache/ulsp"));
    EXPECT_THROW(cache::cache_base({}), core::ConfigError);
}

} // namespace
} // namespace ulsp::test
