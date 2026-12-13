// The engine cache's failure modes: a crash at every checkpoint step, a
// corrupt or foreign checkpoint, a plugin/grammar version bump. The rule
// under test: never a wrong answer — the previous checkpoint, or a rebuild.
#include "engine/cache/column_codec.hpp"
#include "engine/cache/facts_codec.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/reference_sites.hpp"
#include "index_fixture.hpp"

#include <cstring>
#include <memory>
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

TEST(FactsCodec, PreservesPreprocessorSensitivity) {
    analysis::extract::FileFacts facts;
    facts.language = "cpp";
    facts.cpp_preproc_sensitive = true;
    const indexer::Extracted extracted({}, std::move(facts), {});

    cache::ByteWriter writer;
    cache::encode_extracted(writer, extracted);
    const auto bytes = writer.take();
    cache::ByteReader reader(bytes, "preprocessor sensitivity fixture");
    const auto decoded = cache::decode_extracted(reader);
    EXPECT_TRUE(decoded->facts().cpp_preproc_sensitive);

    const auto backing = std::make_shared<const std::string>(bytes);
    cache::ByteReader lazy_reader(*backing, "lazy preprocessor sensitivity fixture");
    const auto lazy = cache::decode_extracted(lazy_reader, backing);
    EXPECT_FALSE(lazy->decoded());
    EXPECT_TRUE(lazy->surface().cpp_preproc_sensitive);
    EXPECT_FALSE(lazy->decoded());
    EXPECT_TRUE(lazy->facts().cpp_preproc_sensitive);
}

TEST(FactsCodec, ValidatesEnclosingDefinitionIndices) {
    using namespace analysis::extract;
    for (const auto enclosing : {kNone, 0U, 1U, kNone - 1U}) {
        for (const auto scope : {kNone, 0U, 1U, kNone - 1U}) {
            SCOPED_TRACE(::testing::Message() << "enclosing=" << enclosing << " scope=" << scope);
            FileFacts facts;
            facts.defs.kind.push_back(DefKind::function);
            facts.defs.name.emplace_back();
            facts.defs.qualified_name.emplace_back();
            facts.defs.range.emplace_back();
            facts.defs.name_range.emplace_back();
            facts.defs.signature.emplace_back();
            facts.defs.doc.emplace_back();
            facts.defs.visibility.emplace_back();
            facts.defs.modifiers.push_back(0);
            facts.defs.parent.push_back(kNone);
            facts.defs.ordinal.push_back(0);
            facts.defs.type.emplace_back();
            facts.refs.context.push_back(RefContext::inherit);
            facts.refs.name.emplace_back();
            facts.refs.range.emplace_back();
            facts.refs.enclosing.push_back(enclosing);
            facts.refs.receiver.emplace_back();
            facts.refs.receiver_is_path.push_back(0);
            facts.refs.receiver_type.emplace_back();
            facts.refs.receiver_via.push_back(TypeVia::none);
            facts.bindings.name.emplace_back();
            facts.bindings.type.emplace_back();
            facts.bindings.scope.push_back(scope);
            const indexer::Extracted extracted({}, std::move(facts), {indexer::DefDigest{}});
            cache::ByteWriter writer;
            cache::encode_extracted(writer, extracted);
            const auto backing = std::make_shared<const std::string>(writer.take());
            cache::ByteReader eager_reader(*backing, "enclosing fixture");
            cache::ByteReader lazy_reader(*backing, "lazy enclosing fixture");
            const auto lazy = cache::decode_extracted(lazy_reader, backing);
            if ((enclosing != kNone && enclosing >= 1U) || (scope != kNone && scope >= 1U)) {
                EXPECT_THROW(cache::decode_extracted(eager_reader), cache::CacheRejected);
                EXPECT_THROW(lazy->surface(), cache::CacheRejected);
                EXPECT_THROW(lazy->facts(), cache::CacheRejected);
            } else {
                EXPECT_NO_THROW(cache::decode_extracted(eager_reader));
                EXPECT_NO_THROW(lazy->surface());
                EXPECT_NO_THROW(lazy->facts());
            }
        }
    }
}

TEST(FactsCodec, PreservesNamespaceDirectiveSpans) {
    analysis::extract::FileFacts facts;
    facts.language = "cpp";
    facts.strings = "libStorefs";
    facts.namespace_directives.name.push_back({0, 3});
    facts.namespace_directives.statement.push_back({2, 22});
    facts.namespace_directives.scope.push_back({0, 40});
    facts.namespace_directives.signature_types.push_back(0);
    facts.namespace_aliases.name.push_back({8, 2});
    facts.namespace_aliases.target.push_back({0, 3});
    facts.namespace_aliases.statement.push_back({9, 20});
    facts.namespace_aliases.scope.push_back({0, 40});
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
    ASSERT_EQ(restored.namespace_aliases.size(), 1U);
    EXPECT_EQ(restored.str(restored.namespace_aliases.name[0]), "fs");
    EXPECT_EQ(restored.str(restored.namespace_aliases.target[0]), "lib");
    EXPECT_EQ(restored.namespace_aliases.statement, extracted.facts().namespace_aliases.statement);
    EXPECT_EQ(restored.namespace_aliases.scope, extracted.facts().namespace_aliases.scope);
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

        const auto file = cache::UlixFile::open(index_path);
        cache::ByteReader records(file.require(5, "RECORDS"), "RECORDS fixture");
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
