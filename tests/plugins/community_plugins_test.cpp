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
    EXPECT_EQ(report.provisional, std::vector<std::string_view>{"receivers"});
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
    const plugin::LanguageSpec& spec = p.manifest.languages.at(0);
    // The type is named: GCC 13 crashes on these designators when it has to deduce it (#369).
    const analysis::parse::Language language(analysis::parse::LanguageSpec{
        .grammar = analysis::find_grammar(p.manifest.grammar),
        .rules = extract::rules_from_plugin(p),
        .highlights = extract::query_text(p.manifest.query(plugin::QueryKind::highlights)),
        .origin = p.origin,
        .extensions = spec.extensions,
        .shared_extensions = spec.shared_extensions,
        .content_markers = spec.content_markers,
        .file_names = spec.filenames,
        .interpreters = spec.shebangs,
        .aliases = spec.aliases,
        .imports = p.rules.imports,
        .entrypoints = p.rules.entrypoints,
    });
    EXPECT_NE(language.highlights(), nullptr)
        << "highlights.scm compiles against " << p.manifest.grammar;
    return extract::extract_file_facts(language, sample, {}).value();
}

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
