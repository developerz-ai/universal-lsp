// The example community plugins under docs/plugins/examples/ load the way a
// third party's would: from a directory, through plugin::load_plugin_dir,
// beside every official plugin without a claim colliding; and the plugin's own
// queries and tables, turned into extraction rules by rules_from_plugin, give
// the FileFacts the walkthrough promises (docs/plugins/authoring.md). A change
// to the plugin API that breaks a plugin written outside plugins/ fails here.
#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/rules_from_plugin.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/grammars.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/plugin/official.hpp"
#include "engine/plugin/registry.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace ulsp {
namespace {

namespace fs = std::filesystem;
namespace extract = analysis::extract;

const fs::path starlark_dir = fs::path(ULSP_PLUGIN_EXAMPLES) / "starlark";

plugin::LoadOptions shipped() {
    plugin::LoadOptions options;
    for (const analysis::Grammar& g : analysis::grammars()) {
        options.official_grammars.emplace_back(g.id);
    }
    return options;
}

// What a third party runs first: the daemon's own load of one plugin dir.
TEST(CommunityPlugins, StarlarkPassesTheCheck) {
    const plugin::CheckReport report = plugin::check_plugin_dir(starlark_dir, shipped());
    EXPECT_EQ(report.name, "starlark");
    EXPECT_EQ(report.version, "0.1.0");
    EXPECT_EQ(report.languages, std::vector<std::string>{"starlark"});
    EXPECT_EQ(report.queries, (std::vector<std::string_view>{"tags", "highlights", "facts"}));
    EXPECT_EQ(report.callbacks, 0U);
}

// Registry throws when two plugins claim one name, extension or file name.
TEST(CommunityPlugins, StarlarkLoadsBesideEveryOfficialPlugin) {
    auto plugins = plugin::load_official_plugins(shipped());
    plugins.push_back(plugin::load_plugin_dir(starlark_dir, shipped()));
    const plugin::Registry registry(std::move(plugins));
    for (const std::string_view path :
         {"BUILD", "pkg/BUILD.bazel", "MODULE.bazel", "tools/defs.bzl", "Tiltfile.star"}) {
        const auto match = registry.for_path(path);
        ASSERT_TRUE(match.has_value()) << path;
        EXPECT_EQ(match->language->id, "starlark") << path;
    }
    EXPECT_EQ(registry.for_path("tools/gen.py")->language->id, "python");
}

constexpr std::string_view kSample =
    R"(load("//tools:cc.bzl", "cc_wrapper", copts = "DEFAULT_COPTS")

DEFAULT_VISIBILITY = ["//visibility:public"]

def _impl(ctx):
    return ctx.files.srcs

stamp = rule(implementation = _impl)

def util_library(name, **kwargs):
    cc_wrapper(name = name, **kwargs)

util_library(name = "util")

sh_test(name = "util_test", srcs = ["util_test.sh"])
)";

extract::FileFacts extract_sample(std::string_view sample = kSample) {
    const plugin::Plugin p = plugin::load_plugin_dir(starlark_dir, shipped());
    const auto& grammar = std::get<plugin::OfficialGrammar>(p.manifest.grammar);
    const plugin::LanguageSpec& spec = p.manifest.languages.at(0);

    analysis::parse::LanguageSpec ls_spec;
    ls_spec.grammar = analysis::find_grammar(grammar.id);
    ls_spec.rules = extract::rules_from_plugin(p);
    ls_spec.highlights = extract::query_text(p.manifest.query(plugin::QueryKind::highlights));
    ls_spec.origin = p.origin;
    ls_spec.extensions = spec.extensions;
    ls_spec.shared_extensions = spec.shared_extensions;
    ls_spec.content_markers = spec.content_markers;
    ls_spec.file_names = spec.filenames;
    ls_spec.interpreters = spec.shebangs;
    ls_spec.aliases = spec.aliases;
    ls_spec.imports = p.rules.imports;
    ls_spec.entrypoints = p.rules.entrypoints;

    const analysis::parse::Language language(std::move(ls_spec));
    EXPECT_NE(language.highlights(), nullptr) << "highlights.scm compiles against " << grammar.id;
    return extract::extract_file_facts(language, sample, {}).value();

    TEST(CommunityPlugins, StarlarkExtractsDefinitionsImportsAndTests) {
        const extract::FileFacts f = extract_sample();
        EXPECT_FALSE(f.syntax_errors);

        std::vector<std::string> defs;
        for (std::size_t i = 0; i < f.defs.size(); ++i) {
            defs.push_back(std::string(extract::to_string(f.defs.kind[i])) + " " +
                           std::string(f.str(f.defs.qualified_name[i])) + " " +
                           std::string(extract::to_string(f.defs.visibility[i])));
        }
        // underscore_is_private marks `_impl` private and says nothing of the rest (`-`).
        EXPECT_EQ(defs, (std::vector<std::string>{
                            "constant DEFAULT_VISIBILITY -",
                            "function _impl private",
                            "function stamp -",
                            "function util_library -",
                            "constant util -",
                            "constant util_test -",
                        }));

        ASSERT_EQ(f.imports.size(), 1U);
        EXPECT_EQ(f.str(f.imports.spec[0]), "//tools:cc.bzl");
        std::vector<std::string> bound;
        for (std::uint32_t i = 0; i < f.imports.bound_count[0]; ++i) {
            bound.emplace_back(f.str(f.imports.bound_names[f.imports.first_bound[0] + i]));
        }
        EXPECT_EQ(bound, (std::vector<std::string>{"cc_wrapper", "copts"}));

        ASSERT_EQ(f.tests.size(), 1U);
        EXPECT_EQ(f.str(f.tests.name[0]), "util_test");
    }

    // MODULE.bazel: `name` names the module and its dependencies, no target.
    TEST(CommunityPlugins, StarlarkModuleDirectivesAreNoTargets) {
        const extract::FileFacts f = extract_sample(R"(module(name = "shop", version = "1.0")

bazel_dep(name = "rules_cc", version = "0.0.9")

cc_library(name = "util")
)");
        ASSERT_EQ(f.defs.size(), 1U);
        EXPECT_EQ(f.str(f.defs.qualified_name[0]), "util");
    }

} // namespace
} // namespace ulsp
