// The bytes of one fixed checkpoint, pinned beside `ulix_format`. A cache says
// which layout it has in that number alone, so a layout changed without it makes
// the next release misread every cache the last one wrote: #223 did that, and
// #312 did again (0.4.0 stopped on any workspace 0.3.0 had indexed).
#include "../core/temp_dir.hpp"
#include "analysis/search/symbol_search.hpp"
#include "engine/cache/byte_codec.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/resolve_codec.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/read_model.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <string_view>

namespace ulsp::test {
namespace {

using namespace analysis::extract;

/// One row or more in every column: a column this leaves out is still a byte.
FileFacts sample_facts() {
    FileFacts f;
    f.language = "cpp";
    f.package = "pkg";
    f.strings = "lib::run label value";
    const StrRef name{5, 3};
    const StrRef qualified{0, 8};
    const StrRef label{9, 5};
    const Range range{{10, 90}, 1, 2, 3, 4};
    const Span span{20, 30};
    const Span scope{0, 99};

    // A function, and a route it serves.
    f.defs.kind = {DefKind::function, DefKind::route};
    f.defs.name = {name, label};
    f.defs.qualified_name = {qualified, label};
    f.defs.range = {range, range};
    f.defs.name_range = {{{12, 15}, 1, 4, 1, 7}, {{16, 19}, 1, 8, 1, 11}};
    f.defs.signature = {span, span};
    f.defs.doc = {{1, 9}, {}};
    f.defs.visibility = {Visibility::file, Visibility::unspecified};
    // The last bit: one put in front of it changes these bytes, and what every cache says.
    f.defs.modifiers = {5, modifier::narrowed};
    static_assert(modifier::narrowed == Modifiers{1} << modifier::last);
    f.defs.parent = {kNone, 0};
    f.defs.ordinal = {2, 0};
    f.defs.type = {label, {}};
    f.defs.parameters = {label, {}};
    f.defs.block = {scope, {}};
    f.defs.receiver = {label, {}};

    f.params.owner = {0};
    f.params.name = {label};
    f.params.span = {span};
    f.params.keyword = {1};

    f.refs.context = {RefContext::call, RefContext::read};
    f.refs.name = {name, label};
    f.refs.range = {range, {{40, 45}, 2, 1, 2, 6}};
    f.refs.enclosing = {0, kNone};
    f.refs.keyword_labels = {1};
    f.refs.keyword_calls = {0};
    f.refs.receiver = {qualified, {}};
    f.refs.receiver_is_path = {1, 0};
    f.refs.receiver_type = {label, {}};
    f.refs.receiver_via = {TypeVia::call_result, TypeVia::none};
    f.refs.guarded = {0, 0};
    f.refs.mixin = {1, 0};

    f.imports.spec = {label};
    f.imports.range = {range};
    f.imports.first_bound = {0};
    f.imports.bound_count = {1};
    f.imports.bound_names = {name};
    f.imports.reexport = {1};
    f.imports.conditional = {1};
    f.imports.restriction = {qualified};
    f.imports.visible = {{66, 77}};
    f.imports.bound_visible = {{66, 78}};
    f.imports.exported_names = {label};
    f.imports.project_wide = {1};

    f.namespace_directives.edit() = {{name}, {span}, {scope}, {CppScope::space}};
    f.namespace_aliases.edit() = {{name}, {label}, {span}, {scope}, {CppScope::type}};
    f.arity.edit() = {{0}, {3}, {0}, {1}, {kAnyArity}, {34}, {37}, {cpp_shape::body}};
    auto& cpp = f.cpp.edit();
    cpp.usings = {{qualified}, {span}, {scope}, {CppScope::block}, {1}};
    cpp.hidden = {{name}, {31}, {scope}, {CppScope::anonymous}, {label}};
    cpp.macro = {label};
    cpp.macro_at = {32};
    cpp.macro_form = {analysis::extract::MacroForm::object};
    cpp.macro_def = {analysis::extract::kNone};
    cpp.macro_makes = {36};
    cpp.handed = {{0}, {1}, {name}, {3}};
    cpp.conditionals = {span};
    cpp.condition = {33};
    cpp.inline_namespaces = {0};
    cpp.argument_call = {0};
    cpp.argument_type = {label};
    cpp.given = {{1}, {label}, {2}};
    cpp.angled = {0};
    cpp.include_once = true;

    f.literals = {{label}, {{15, 5}}, {range}};
    f.tests = {{static_cast<TestKind>(1)}, {name}, {range}, {0}};
    f.routes.edit() = {{1, 1}, {0, kNone}, {{}, qualified}, {{}, name}, {1, 0}};
    f.bindings = {{name}, {label}, {0}, {35}, {span}};
    f.code_spans.edit() = {{label}, {6}, {name}};
    f.macro_blocks = {scope};
    f.macro_names = {name};
    f.given.edit() = {{span}, {label}, {kNone}};
    f.snippets = {scope};
    f.snippet_languages = {name};
    f.partial = true;
    f.syntax_errors = true;
    f.cpp_preproc_sensitive = true;
    return f;
}

cache::CheckpointState sample_state() {
    const core::Hash128 content{11, 12};
    const std::string docs = indexer::encode_docs({"doc head", ""});
    auto record = std::make_shared<indexer::FileRecord>();
    record->path = "src/run.cpp";
    record->content = content;
    record->extracted = std::make_shared<const indexer::Extracted>(
        FactsKey{content, 13}, sample_facts(),
        std::vector<indexer::DefDigest>{{14, 15, 24}, {22, 22, 0}}, std::string{},
        indexer::Extracted::Beside{.words = "words", .docs = docs, .prose = "prose"});
    record->file_node = 1;
    record->def_nodes = {2, 3};
    record->resolved.keyword_targets = {{1, 2, 0}};
    record->resolved.proven_refs = {{0, 2}, {1, 0}};
    record->resolved.trusted_refs = {1};
    auto config = std::make_shared<indexer::FileRecord>();
    config->path = "tsconfig.json";
    config->content = {16, 17};
    config->config = "{}";
    auto csharp = std::make_shared<indexer::FileRecord>();
    csharp->path = "src/Till.cs";
    csharp->content = {41, 42};
    auto nominal = sample_facts();
    nominal.language = "csharp";
    const StrRef identity{static_cast<std::uint32_t>(nominal.strings.size()), 6};
    nominal.strings += "Till`0";
    nominal.defs.csharp_identity = {{}, identity};
    nominal.refs.csharp_identity = {identity, {}};
    nominal.bindings.at.clear();
    csharp->extracted = std::make_shared<const indexer::Extracted>(
        FactsKey{csharp->content, 43}, std::move(nominal),
        std::vector<indexer::DefDigest>{{44, 44, 0}, {45, 45, 0}});
    csharp->file_node = 4;
    csharp->def_nodes = {5, 6};

    indexer::ReadModelChange change;
    change.upserts = {{record,
                       {{1, 2, analysis::graph::EdgeKind::contains},
                        {2, 1, analysis::graph::kLastEdgeKind},
                        {2, 2, analysis::graph::EdgeKind::calls_candidate,
                         analysis::graph::Provenance::heuristic, 3}}},
                      {config, {}},
                      {csharp, {}}};
    change.pagerank = [](std::uint64_t id) { return static_cast<float>(id) * 0.25F; };
    auto model = std::make_shared<indexer::ReadModel>();
    model->apply(change);

    analysis::resolve::FileResolution resolution;
    resolution.imports = {{{0}, true, true, "original", "implicit", true}};
    resolution.edges = {{0,
                         {0, 0},
                         analysis::graph::EdgeKind::calls_candidate,
                         analysis::graph::Provenance::heuristic,
                         3}};
    // The last one: a kind added after it changes these bytes as well.
    resolution.edges.push_back({0, {0, 0}, analysis::graph::kLastEdgeKind});
    resolution.consulted = {"run"};
    resolution.import_stems = {"label"};
    resolution.parked = 4;
    resolution.over_cap = 5;
    resolution.external = 6;
    cache::ResolutionEncoder encoder;
    encoder.add(resolution);
    encoder.add({});
    encoder.add({});

    cache::CheckpointState state;
    state.meta = {"0.0.0", "/root", 7, 8, 3, true, ""};
    state.languages = {{"cpp", 13}, {"csharp", 43}};
    state.files = {{"src/run.cpp", {18, 19, 20, 22}, content, 21, "cpp"},
                   {"src/Till.cs", {46, 47, 48, 49}, csharp->content, 50, "csharp"}};
    state.resolutions = encoder.finish();
    state.search = cache::encode_cold_block(analysis::search::SymbolSearch::save(model->table));
    state.model = std::move(model);
    return state;
}

/// Every file of the checkpoint, names included, as one hash.
std::uint64_t layout_hash(const std::filesystem::path& dir) {
    std::map<std::string, std::string> files;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        std::ifstream in(entry.path(), std::ios::binary);
        files.emplace(entry.path().filename().string(),
                      std::string(std::istreambuf_iterator<char>(in), {}));
    }
    std::string all;
    for (const auto& [name, bytes] : files) {
        all += name;
        all += ":" + std::to_string(bytes.size()) + ":";
        all += bytes;
    }
    return core::hash64(all);
}

TEST(CacheLayout, ChangesOnlyWithItsFormatNumber) {
    // Add a line for a new format. Never edit the last one: caches with its
    // number are on users' disks, and would be read as the new layout.
    const std::map<std::uint32_t, std::uint64_t> pinned = {
        {20, 9806613988901145648ULL},
        {21, 11209793132633523291ULL},
        {22, 18347574728257924769ULL},
        {23, 15071865831949600968ULL},
        // 24 to 28 are layouts between two releases that no build of this tree writes:
        // branches met there (engine/cache/ulix.hpp says what each changed).
        {29, 5868701427210795995ULL},
        {30, 4270511940259873762ULL},
        {31, 17408821249886682668ULL},
        {32, 2076888774384604094ULL},
        {33, 10825191798708141206ULL},
        {34, 16294113246527671800ULL},
        {35, 18344359976661951010ULL},
        {36, 14848267159776834846ULL},
        {37, 15498685826457902244ULL},
        {38, 4784659760585068818ULL},
        {39, 17630407702190788487ULL},
        {40, 14237458504292015135ULL},
        {41, 16676012284591749551ULL},
    };
    const TempDir dir;
    cache::write_checkpoint(dir.path(), sample_state(), {});

    const auto loaded = cache::load_checkpoint(dir.path(), {});
    const auto& records = loaded.state.records;
    ASSERT_EQ(records.size(), 3U);
    const auto source = [&](std::string_view path) {
        return std::ranges::find_if(records,
                                    [&](const auto& record) { return record->path == path; });
    };
    const auto cpp = source("src/run.cpp");
    ASSERT_NE(cpp, records.end());
    ASSERT_TRUE((*cpp)->extracted);
    EXPECT_NO_THROW((void)(*cpp)->extracted->facts()) << "the sample is valid";
    const auto csharp = source("src/Till.cs");
    ASSERT_NE(csharp, records.end());
    ASSERT_TRUE((*csharp)->extracted);
    const auto& nominal = (*csharp)->extracted->facts();
    ASSERT_EQ(nominal.defs.csharp_identity.size(), 2U);
    EXPECT_EQ(nominal.str(nominal.defs.csharp_identity.back()), "Till`0");

    const auto hash = layout_hash(dir.path());
    ASSERT_EQ(pinned.rbegin()->first, cache::ulix_format) << "pin the new format's bytes: " << hash;
    EXPECT_EQ(hash, pinned.rbegin()->second)
        << "what a checkpoint stores changed: raise `ulix_format` (engine/cache/ulix.hpp), "
           "then add its line here";
}

TEST(CacheLayout, RejectsChecksummedFormat40Checkpoint) {
    const TempDir dir;
    cache::write_checkpoint(dir.path(), sample_state(), {});
    const auto path = dir.path() / "index.ulix";
    auto bytes = [&] {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    }();
    constexpr std::size_t format_offset = 8;
    constexpr std::size_t checksum_offset = 32;
    ASSERT_GE(bytes.size(), 64U);
    cache::ByteWriter format;
    format.u32(40);
    bytes.replace(format_offset, sizeof(std::uint32_t), format.take());
    cache::ByteWriter checksum;
    checksum.u64(core::hash64(std::string_view(bytes).substr(0, checksum_offset)));
    bytes.replace(checksum_offset, sizeof(std::uint64_t), checksum.take());
    cache::write_atomic(path, bytes);

    try {
        (void)cache::load_checkpoint(dir.path(), {});
        FAIL() << "format 40 was accepted";
    } catch (const cache::CacheRejected& e) {
        const auto reason = "format 40, this binary reads " + std::to_string(cache::ulix_format);
        EXPECT_TRUE(e.problem().ends_with(reason)) << e.problem();
    }
}

} // namespace
} // namespace ulsp::test
