// The bytes of one fixed checkpoint, pinned beside `ulix_format`. A cache says
// which layout it has in that number alone, so a layout changed without it makes
// the next release misread every cache the last one wrote: #223 did that, and
// #312 did again (0.4.0 stopped on any workspace 0.3.0 had indexed).
#include "../../../analysis/src/resolve/file_record.hpp"
#include "../../../analysis/src/resolve/file_set.hpp"
#include "../core/temp_dir.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/resolve/resolver.hpp"
#include "analysis/search/symbol_search.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/resolve_codec.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/read_model.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>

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

    f.defs.kind = {DefKind::function};
    f.defs.name = {name};
    f.defs.qualified_name = {qualified};
    f.defs.range = {range};
    f.defs.name_range = {{{12, 15}, 1, 4, 1, 7}};
    f.defs.signature = {span};
    f.defs.doc = {{1, 9}};
    f.defs.visibility = {Visibility::file};
    f.defs.modifiers = {5};
    f.defs.parent = {kNone};
    f.defs.ordinal = {2};
    f.defs.type = {label};
    f.defs.static_parameters = {label};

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

    f.imports.spec = {label};
    f.imports.range = {range};
    f.imports.first_bound = {0};
    f.imports.bound_count = {1};
    f.imports.bound_names = {name};
    f.imports.reexport = {1};
    f.imports.visible_until = {77};

    f.namespace_directives = {{name}, {span}, {scope}, {CppScope::space}};
    f.namespace_aliases = {{name}, {label}, {span}, {scope}, {CppScope::type}};
    auto& cpp = f.cpp.edit();
    cpp.usings = {{qualified}, {span}, {scope}, {CppScope::block}, {1}};
    cpp.hidden = {{name}, {31}, {scope}, {CppScope::anonymous}};
    cpp.macro = {label};
    cpp.macro_at = {32};
    cpp.conditionals = {span};
    cpp.condition = {33};
    cpp.inline_namespaces = {0};
    cpp.argument_call = {0};
    cpp.argument_type = {label};
    cpp.parameter_owner = {0};
    cpp.parameter_type = {label};
    cpp.parameter_offset = {10};
    cpp.arity = {{0}, {3}, {0}, {1}, {kAnyArity}, {34}, {cpp_shape::body}};
    cpp.angled = {0};
    cpp.include_once = true;

    f.literals = {{label}, {{15, 5}}, {range}};
    f.tests = {{static_cast<TestKind>(1)}, {name}, {range}, {0}};
    f.bindings = {{name}, {label}, {0}, {35}, {3}, {span}};
    f.code_spans = {{label}, {6}, {name}};
    f.partial = true;
    f.syntax_errors = true;
    f.cpp_preproc_sensitive = true;
    return f;
}

cache::CheckpointState sample_state() {
    const core::Hash128 content{11, 12};
    auto record = std::make_shared<indexer::FileRecord>();
    record->path = "src/run.cpp";
    record->content = content;
    record->extracted = std::make_shared<const indexer::Extracted>(
        FactsKey{content, 13}, sample_facts(),
        std::vector<indexer::DefDigest>{{"doc head", 14, 15}});
    record->file_node = 1;
    record->def_nodes = {2};
    record->keyword_targets = {{1, 2, 0}};
    auto config = std::make_shared<indexer::FileRecord>();
    config->path = "tsconfig.json";
    config->content = {16, 17};
    config->config = "{}";

    indexer::ReadModelChange change;
    change.upserts = {{record,
                       {{1, 2, analysis::graph::EdgeKind::contains},
                        {2, 1, analysis::graph::kLastEdgeKind},
                        {2, 2, analysis::graph::EdgeKind::calls_candidate,
                         analysis::graph::Provenance::heuristic, 3}}},
                      {config, {}}};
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

    cache::CheckpointState state;
    state.meta = {"0.0.0", "/root", 7, 8, 3, true, ""};
    state.languages = {{"cpp", 13}};
    state.files = {{"src/run.cpp", {18, 19, 20}, content, 21, 0, "cpp"}};
    state.resolutions = encoder.finish();
    state.search = cache::encode_cold_block(analysis::search::SymbolSearch(model->table).save());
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
        all += name + ":" + std::to_string(bytes.size()) + ":" + bytes;
    }
    return core::hash64(all);
}

TEST(CacheLayout, ChangesOnlyWithItsFormatNumber) {
    // Add a line for a new format. Never edit the last one: caches with its
    // number are on users' disks, and would be read as the new layout.
    const std::map<std::uint32_t, std::uint64_t> pinned = {
        {20, 9806613988901145648ULL}, {21, 6196475791348078835ULL}, {22, 6944606254720704676ULL},
        {23, 5230303277418853937ULL}, {24, 5443025932437314463ULL}, {25, 2194727880764681321ULL},
    };
    const TempDir dir;
    cache::write_checkpoint(dir.path(), sample_state(), {});

    const auto loaded = cache::load_checkpoint(dir.path(), {});
    ASSERT_EQ(loaded.state.records.size(), 2U);
    EXPECT_NO_THROW((void)loaded.state.records[0]->extracted->facts()) << "the sample is valid";

    ASSERT_EQ(pinned.rbegin()->first, cache::ulix_format) << "pin the new format's bytes here";
    EXPECT_EQ(layout_hash(dir.path()), pinned.rbegin()->second)
        << "what a checkpoint stores changed: raise `ulix_format` (engine/cache/ulix.hpp), "
           "then add its line here";
}

TEST(FactsCodec, MemberAliasTargetChangesIncludeSignature) {
    namespace resolve = analysis::resolve;
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    const auto signature = [cpp](std::string_view text) {
        auto facts = std::make_shared<analysis::extract::FileFacts>(
            analysis::extract::extract_file_facts(*cpp, text, {}).value());
        resolve::FileRecord file;
        file.source = resolve::in_memory(facts);
        analysis::StringPool strings;
        resolve::FileSet files;
        file.cpp_owners.edit() = resolve::cpp_owners(strings, *facts);
        return resolve::include_signature(strings, file, files);
    };
    EXPECT_NE(signature("struct Box { using type = int; };"),
              signature("struct Box { using type = long; };"));
}

TEST(FactsCodec, MemberAliasChangeReresolvesIncluder) {
    namespace resolve = analysis::resolve;
    const auto* cpp = analysis::parse::LanguageRegistry::builtin().find("cpp");
    ASSERT_NE(cpp, nullptr);
    const auto source = [cpp](std::string_view text) {
        return resolve::in_memory(std::make_shared<analysis::extract::FileFacts>(
            analysis::extract::extract_file_facts(*cpp, text, {}).value()));
    };
    resolve::Resolver resolver;
    resolver.upsert("box.h", source("struct Box { using type = int; };"));
    const auto dependent = resolver.upsert("main.cpp", source("#include \"box.h\"\nBox b;"));
    resolver.resolve([](auto, auto) {});
    resolver.upsert("box.h", source("struct Box { using type = long; };"));
    std::vector<resolve::FileId> resolved;
    resolver.resolve([&](auto file, auto) { resolved.push_back(file); });
    EXPECT_NE(std::find(resolved.begin(), resolved.end(), dependent), resolved.end());
}

} // namespace
} // namespace ulsp::test
