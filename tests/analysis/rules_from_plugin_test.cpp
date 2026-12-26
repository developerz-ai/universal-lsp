// The plugin -> ExtractionRules bridge, and the registry built on it: every
// field maps one to one, the enum spellings agree on both sides, and the
// official plugins are what the built-in registry serves.
#include "analysis/extract/rules_from_plugin.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/grammars.hpp"
#include "engine/plugin/official.hpp"
#include "engine/plugin/registry.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using namespace ulsp::analysis;
using ulsp::plugin::Plugin;

Plugin plugin_from(const std::map<std::string, std::string, std::less<>>& files) {
    ulsp::plugin::LoadOptions options;
    for (const auto& g : grammars()) {
        options.official_grammars.emplace_back(g.id);
    }
    const ulsp::plugin::FileReader reader =
        [&files](std::string_view relative) -> std::optional<std::string> {
        const auto it = files.find(relative);
        return it == files.end() ? std::nullopt : std::optional<std::string>(it->second);
    };
    return ulsp::plugin::load_plugin("mem", reader, options);
}

TEST(RulesFromPlugin, MapsQueriesAndTheExtractionTable) {
    const Plugin p = plugin_from({
        {"plugin.lua", R"lua(return {
  name = "x", version = "0.1.0", engine = ">=1.0",
  languages = { { id = "x", extensions = { ".x" } } },
  grammar = { official = "rust" },
  queries = { tags = "(identifier) @name", facts = "queries/facts.scm",
              locals = "(block) @local.scope", injections = "(string_literal) @injection.content" },
  extraction = {
    qualifier = "::",
    wrappers = { "attribute_item" },
    name_visibility = "capitalized_is_public",
    keywords = {
      { token = "pub", visibility = "public" },
      { token = "crate", visibility = "internal" },
      { token = "async", modifiers = { "async", "const" } },
    },
  },
})lua"},
        {"queries/facts.scm", "(function_item name: (identifier) @name) @definition.function"},
    });
    const auto r = extract::rules_from_plugin(p);
    EXPECT_EQ(r.tags_query, "(identifier) @name");
    EXPECT_EQ(r.facts_query, "(function_item name: (identifier) @name) @definition.function");
    EXPECT_EQ(r.locals_query, "(block) @local.scope");
    EXPECT_EQ(r.injections_query, "(string_literal) @injection.content");
    EXPECT_EQ(r.qualifier, "::");
    EXPECT_EQ(r.wrappers, (std::vector<std::string>{"attribute_item"}));
    EXPECT_EQ(r.name_visibility, extract::NameVisibility::capitalized_is_public);
    ASSERT_EQ(r.keywords.size(), 3U);
    EXPECT_EQ(r.keywords[0].token, "pub");
    EXPECT_EQ(r.keywords[0].visibility, extract::Visibility::public_);
    EXPECT_EQ(r.keywords[0].modifiers, 0U);
    EXPECT_EQ(r.keywords[1].visibility, extract::Visibility::internal);
    EXPECT_EQ(r.keywords[2].visibility, extract::Visibility::unspecified);
    EXPECT_EQ(r.keywords[2].modifiers, extract::modifier::async_ | extract::modifier::const_);
}

TEST(RulesFromPlugin, AnEmptyPluginGivesTheDefaults) {
    const Plugin p = plugin_from({{"plugin.lua", R"lua(return {
  name = "x", version = "0.1.0", engine = ">=1.0",
  languages = { { id = "x", extensions = { ".x" } } },
  grammar = { official = "json" },
})lua"}});
    const auto r = extract::rules_from_plugin(p);
    const extract::ExtractionRules defaults;
    EXPECT_TRUE(r.tags_query.empty()); // the grammar's tags.scm
    EXPECT_TRUE(r.facts_query.empty());
    EXPECT_EQ(r.qualifier, defaults.qualifier);
    EXPECT_TRUE(r.keywords.empty());
    EXPECT_EQ(r.name_visibility, extract::NameVisibility::none);
}

// The bridge maps by index; these pin that both sides spell each value alike.
TEST(RulesFromPlugin, PluginSpellingsMatchTheExtractionVocabulary) {
    for (std::size_t i = 0; i < ulsp::plugin::modifier_names.size(); ++i) {
        EXPECT_EQ(extract::modifier_name(extract::Modifiers{1} << i),
                  ulsp::plugin::modifier_names[i]);
    }
    for (std::size_t i = 0; i < ulsp::plugin::visibility_names.size(); ++i) {
        EXPECT_EQ(extract::to_string(static_cast<extract::Visibility>(i + 1)),
                  ulsp::plugin::visibility_names[i]);
    }
}

TEST(RulesFromPlugin, MapsTheReceiverTable) {
    const Plugin p = plugin_from({{"plugin.lua", R"lua(return {
  name = "x", version = "0.1.0", engine = ">=1.0",
  languages = { { id = "x", extensions = { ".x" } } },
  grammar = { official = "json" },
  receivers = {
    member_access = { "arrow", "colon" },
    constructions = { "type_call", "literal", "any_case_literal", "new_method" },
    constructors = { "initialize" },
    instance_separator = "#",
    declarations = "type_name",
    implicit_self = true,
    directory_package = true,
    members_only = true,
    callable_fields = true,
    foreign_names = "global",
    globals = { "JSON" },
  },
})lua"}});
    const auto r = extract::rules_from_plugin(p).receivers;
    EXPECT_TRUE(r.arrow && r.colon);
    EXPECT_TRUE(r.type_call && r.literal && r.any_case_literal && r.new_method);
    EXPECT_EQ(r.constructors, std::vector<std::string>{"initialize"});
    EXPECT_EQ(r.instance_separator, "#");
    EXPECT_EQ(r.declarations, extract::DeclarationOrder::type_name);
    EXPECT_TRUE(r.implicit_self && r.directory_package && r.members_only && r.callable_fields);
    EXPECT_EQ(r.foreign_names, extract::ForeignNames::global);
    EXPECT_EQ(r.globals, std::vector<std::string>{"JSON"});

    EXPECT_TRUE(r.family.empty() && !r.elsewhere.file_class && !r.elsewhere.accessors);

    const Plugin go = plugin_from({{"plugin.lua", R"lua(return {
  name = "x", version = "0.1.0", engine = ">=1.0",
  languages = { { id = "x", extensions = { ".x" } } },
  grammar = { official = "json" },
  receivers = { constructions = { "new_method" }, declarations = "name_type" },
})lua"}});
    const auto g = extract::rules_from_plugin(go).receivers;
    EXPECT_FALSE(g.arrow || g.colon || g.type_call || g.literal || g.any_case_literal);
    EXPECT_TRUE(g.new_method);
    EXPECT_EQ(g.declarations, extract::DeclarationOrder::name_type);
    EXPECT_FALSE(g.implicit_self || g.directory_package || g.callable_fields);
    EXPECT_EQ(g.foreign_names, extract::ForeignNames::none);
    EXPECT_TRUE(g.globals.empty());
}

TEST(RulesFromPlugin, MapsTheReopenedTable) {
    const Plugin p = plugin_from({{"plugin.lua", R"lua(return {
  name = "x", version = "0.1.0", engine = ">=1.0",
  languages = { { id = "x", extensions = { ".x" } } },
  grammar = { official = "json" },
  extraction = { keywords = { { token = "part", modifiers = { "partial" } } } },
  reopened = {
    kinds = { "module", "enum" },
    apart_by = { "base" },
    package_files = { "Pack", "*.pack" },
    nested_packages = false,
  },
})lua"}});
    const auto rules = extract::rules_from_plugin(p);
    ASSERT_EQ(rules.keywords.size(), 1U);
    EXPECT_EQ(rules.keywords.front().modifiers, extract::modifier::partial);
    EXPECT_EQ(rules.reopened.kinds,
              (std::vector{extract::DefKind::module, extract::DefKind::enum_}));
    EXPECT_FALSE(rules.reopened.apart_by_method);
    EXPECT_TRUE(rules.reopened.apart_by_base);
    EXPECT_EQ(rules.reopened.package_files, (std::vector<std::string>{"Pack", "*.pack"}));
    EXPECT_FALSE(rules.reopened.nested_packages);

    const extract::ExtractionRules none;
    EXPECT_TRUE(none.reopened.kinds.empty());
    EXPECT_TRUE(none.reopened.nested_packages);
}

void change(bool& field) {
    field = !field;
}

void change(std::uint32_t& field) {
    ++field;
}

void change(std::string& field) {
    field += "x";
}

void change(std::vector<std::string>& field) {
    field.emplace_back("x");
}

void change(std::vector<extract::KeywordRule>& field) {
    field.push_back({.token = "x", .visibility = {}, .modifiers = 0});
}

void change(std::vector<ulsp::plugin::SingularEnding>& field) {
    field.push_back({.many = "xs", .one = "x"});
}

void change(std::vector<ulsp::plugin::RunRule>& field) {
    field.push_back({.target = "work", .spellings = {"later"}});
}

template <class Enum>
    requires std::is_enum_v<Enum>
void change(Enum& field) {
    field = static_cast<Enum>(static_cast<int>(field) + 1);
}

/// The fingerprint after a change to each rule alone.
template <std::size_t... I>
std::set<std::string> fingerprints(std::index_sequence<I...>) {
    std::set<std::string> out;
    const auto one = [&out]<std::size_t N>(std::integral_constant<std::size_t, N>) {
        extract::ExtractionRules rules;
        // The bindings name every field: a new one stops this compiling. The queries are
        // hashed as texts, beside the rules.
        auto& [tags, facts, locals, injections, qualifier, module_qualifier, setter, keywords,
               wrappers, annotations, provider_files, names, receivers, singular, reopened, limit,
               runs] = rules;
        static_cast<void>(std::tie(tags, facts, locals, injections));
        static_cast<void>(provider_files); // the resolver's
        auto& [arrow, colon, type_call, literal, any_case, new_method, constructors, separator,
               order, self, package, members, callable, unseen, foreign, globals, agreeing, family,
               elsewhere] = receivers;
        // No extraction reads them.
        static_cast<void>(std::tie(constructors, separator, reopened, foreign, family, elsewhere));
        const auto all =
            std::tie(qualifier, module_qualifier, setter, keywords, wrappers, annotations, names,
                     limit, arrow, colon, type_call, literal, any_case, new_method, order, self,
                     package, members, callable, unseen, globals, agreeing, singular, runs);
        static_assert(std::tuple_size_v<decltype(all)> == sizeof...(I));
        change(std::get<N>(all));
        out.insert(extract::rules_fingerprint(rules, {}));
    };
    (one(std::integral_constant<std::size_t, I>{}), ...);
    return out;
}

// A rule left out of the key serves the facts another rule extracted.
TEST(RulesFromPlugin, EveryRuleIsPartOfTheFingerprint) {
    constexpr std::size_t rules = 24;
    auto all = fingerprints(std::make_index_sequence<rules>{});
    all.insert(extract::rules_fingerprint({}, {}));
    EXPECT_EQ(all.size(), rules + 1) << "two different rule sets have one fingerprint";
}

// Lists that differ are keys that differ, however their entries are spelled: each
// list is framed by its length.
TEST(RulesFromPlugin, NoTwoListsOfRulesShareAFingerprint) {
    extract::ExtractionRules keyword;
    keyword.keywords.push_back(
        {.token = "static", .visibility = extract::Visibility::unspecified, .modifiers = 1});
    extract::ExtractionRules wrapper;
    wrapper.wrappers.emplace_back("static/0/1");
    EXPECT_NE(extract::rules_fingerprint(keyword, {}), extract::rules_fingerprint(wrapper, {}));
}

TEST(RulesFromPlugin, BuiltinRegistryServesEachLanguageFromItsPlugin) {
    const auto& registry = parse::LanguageRegistry::builtin();
    for (const auto& lang : registry.languages()) {
        SCOPED_TRACE(std::string(lang->id()));
        // markdown's plugin keeps the grammar's tags.scm; every other plugin ships its own.
        EXPECT_EQ(lang->rules().tags_query.empty(), lang->id() == "markdown");
    }
    // Detection comes from plugins/lua/plugin.lua, file names included.
    const auto& lua = registry.find("lua")->spec();
    EXPECT_NE(std::ranges::find(lua.file_names, ".luacheckrc"), lua.file_names.end());
    EXPECT_EQ(registry.detect(".busted", {}), registry.find("lua"));
    EXPECT_EQ(registry.find("ruby")->spec().imports.resolvers.size(), 2U);
    EXPECT_TRUE(registry.find("ruby")->spec().imports.wildcard);
    const auto& ruby = registry.find("ruby")->rules();
    for (const auto word :
         {"perform_later", "perform_now", "perform_async", "perform_in", "perform_at"}) {
        EXPECT_EQ(ruby.run_target(word), "perform");
    }
    EXPECT_TRUE(ruby.run_target("perform_later!").empty());
    EXPECT_TRUE(registry.find("lua")->rules().run_target("perform_later").empty());
}

TEST(RulesFromPlugin, RunsOrderIsCanonicalAndTheTargetIsFingerprinted) {
    const auto lower = [](const std::string& runs) {
        return extract::rules_from_plugin(plugin_from({{"plugin.lua", R"lua(return {
  name = "x", version = "0.1.0", engine = ">=1.0",
  languages = { { id = "x", extensions = { ".x" } } },
  grammar = { official = "ruby" }, runs = )lua" + runs + "}"}}));
    };
    const auto a = lower("{ work = { 'now', 'later' }, check = { 'check_now' } }");
    const auto b = lower("{ check = { 'check_now' }, work = { 'later', 'now' } }");
    const auto c = lower("{ check = { 'check_now' }, run = { 'later', 'now' } }");
    EXPECT_EQ(a.run_target("later"), "work");
    EXPECT_EQ(extract::rules_fingerprint(a, {}), extract::rules_fingerprint(b, {}));
    EXPECT_NE(extract::rules_fingerprint(b, {}), extract::rules_fingerprint(c, {}));
}

// Every process holds the registry: it must not copy what the binary holds.
TEST(RulesFromPlugin, BuiltinQueriesAreTheBinarysOwnText) {
    for (const auto& lang : parse::LanguageRegistry::builtin().languages()) {
        const auto& rules = lang->rules();
        for (const auto text :
             {rules.tags_query.view(), rules.facts_query.view(), rules.locals_query.view(),
              rules.injections_query.view(), lang->spec().highlights.view()}) {
            if (!text.empty()) {
                EXPECT_EQ(text.data(), ulsp::plugin::official_text(text).data()) << lang->id();
            }
        }
    }
}

TEST(RulesFromPlugin, LocalsRunOnlyWhenAPredicateReadsThem) {
    const auto& registry = parse::LanguageRegistry::builtin();
    // Ruby's tags.scm says `#is-not? local`; Elixir's queries never ask.
    EXPECT_NE(registry.find("ruby")->queries().locals(), nullptr);
    EXPECT_FALSE(registry.find("elixir")->rules().locals_query.empty());
    EXPECT_EQ(registry.find("elixir")->queries().locals(), nullptr);
}

} // namespace
