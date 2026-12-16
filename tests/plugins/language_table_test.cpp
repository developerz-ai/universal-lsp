// The table the build makes of the official plugins (analysis/official_languages.hpp)
// answers for a plugin nobody has loaded. Each row is held here against the plugin
// itself, and each language's extractor version against the bytes it has hashed since
// 0.4.1, spelled out below apart from the code that computes it: a version that moves
// without reason re-extracts every file of every user.
#include "analysis/extract/rules_from_plugin.hpp"
#include "analysis/official_languages.hpp"
#include "engine/core/hash.hpp"
#include "engine/plugin/official.hpp"
#include "engine/version.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp {
namespace {

using analysis::OfficialRow;
using plugin::QueryKind;

plugin::Plugin loaded(const OfficialRow& row) {
    plugin::LoadOptions options;
    options.official_grammars.emplace_back(row.id);
    return plugin::load_official_plugin(row.dir, options);
}

std::vector<std::string> strings(std::span<const std::string_view> list) {
    return {list.begin(), list.end()};
}

void frame(std::string& out, std::string_view part) {
    out += std::to_string(part.size()) + ":" + std::string(part);
}

/// The rules part of the hashed bytes, as 0.4.1 spelled it.
std::string rules_bytes(const analysis::extract::ExtractionRules& r, std::string_view types) {
    std::string out;
    frame(out, r.qualifier);
    frame(out, r.setter_suffix);
    for (const auto& k : r.keywords) {
        frame(out, k.token + "/" + std::to_string(static_cast<int>(k.visibility)) + "/" +
                       std::to_string(k.modifiers));
    }
    for (const auto& w : r.wrappers) {
        frame(out, w);
    }
    frame(out, std::to_string(static_cast<int>(r.name_visibility)));
    frame(out, std::to_string(r.match_limit));
    const auto& rc = r.receivers;
    std::string receivers = "receivers/";
    for (const auto& [set, letter] :
         {std::pair{rc.arrow, 'a'}, std::pair{rc.colon, 'c'}, std::pair{rc.type_call, 't'},
          std::pair{rc.literal, 'l'}, std::pair{rc.any_case_literal, 'L'},
          std::pair{rc.new_method, 'n'}}) {
        receivers += set ? std::string(1, letter) : std::string();
    }
    receivers += "/" + std::to_string(static_cast<int>(rc.declarations)) + "/";
    receivers += rc.implicit_self ? "s" : "";
    receivers += rc.directory_package ? "d" : "";
    receivers += rc.members_only ? "m" : "";
    frame(out, receivers + "/" + std::to_string(static_cast<int>(rc.unseen_names)));
    if (!types.empty()) {
        frame(out, types);
    }
    return out;
}

TEST(LanguageTable, HoldsARowForEveryPluginAndGrammar) {
    EXPECT_EQ(analysis::official_rows().size(), plugin::official_plugins().size());
    EXPECT_EQ(analysis::official_rows().size(), analysis::grammars().size());
    for (const auto& grammar : analysis::grammars()) {
        EXPECT_NE(analysis::find_official_row(grammar.id), nullptr) << grammar.id;
    }
    EXPECT_EQ(analysis::find_official_row("klingon"), nullptr);
}

TEST(LanguageTable, EveryRowSaysWhatItsPluginSays) {
    for (const OfficialRow& row : analysis::official_rows()) {
        SCOPED_TRACE(std::string(row.dir));
        const plugin::Plugin p = loaded(row);
        ASSERT_EQ(p.manifest.languages.size(), 1U);
        const auto& lang = p.manifest.languages.front();
        EXPECT_EQ(row.id, lang.id);
        EXPECT_EQ(strings(row.extensions), lang.extensions);
        EXPECT_EQ(strings(row.shared_extensions), lang.shared_extensions);
        EXPECT_EQ(strings(row.content_markers), lang.content_markers);
        EXPECT_EQ(strings(row.file_names), lang.filenames);
        EXPECT_EQ(strings(row.interpreters), lang.shebangs);
        EXPECT_EQ(strings(row.aliases), lang.aliases);
        EXPECT_EQ(row.types, p.rules.types.has_value());

        const auto text = [&](std::string_view path) {
            return path.empty() ? std::string_view{} : plugin::official_file(row.dir, path);
        };
        EXPECT_EQ(text(row.tags), p.manifest.query(QueryKind::tags));
        EXPECT_EQ(text(row.facts), p.manifest.query(QueryKind::facts));
        EXPECT_EQ(text(row.locals), p.manifest.query(QueryKind::locals));
        EXPECT_EQ(text(row.injections), p.manifest.query(QueryKind::injections));
        EXPECT_EQ(text(row.highlights), p.manifest.query(QueryKind::highlights));
    }
}

TEST(LanguageTable, ExtractorVersionsHashTheBytesTheyAlwaysDid) {
    for (const OfficialRow& row : analysis::official_rows()) {
        SCOPED_TRACE(std::string(row.dir));
        const plugin::Plugin p = loaded(row);
        const auto& grammar = *analysis::find_grammar(row.id);
        const std::string& tags = p.manifest.query(QueryKind::tags);
        std::string bytes;
        frame(bytes, ULSP_VERSION_STRING);
        frame(bytes, analysis::parse::kExtractorRevision);
        frame(bytes, row.id);
        frame(bytes, std::to_string(ts_language_abi_version(grammar.language)));
        if (const auto* meta = ts_language_metadata(grammar.language)) {
            frame(bytes, std::to_string(meta->major_version) + "." +
                             std::to_string(meta->minor_version) + "." +
                             std::to_string(meta->patch_version));
        }
        frame(bytes, tags.empty() ? grammar.tags_query : std::string_view(tags));
        frame(bytes, p.manifest.query(QueryKind::facts));
        frame(bytes, p.manifest.query(QueryKind::locals));
        frame(bytes, p.manifest.query(QueryKind::injections));
        bytes += rules_bytes(analysis::extract::rules_from_plugin(p),
                             p.rules.types ? analysis::types::fingerprint(
                                                 analysis::types::from_plugin(*p.rules.types))
                                           : std::string());
        EXPECT_EQ(analysis::parse::LanguageRegistry::builtin().find(row.id)->extractor_version(),
                  core::hash64(bytes));
    }
}

// The same spec given as data has the version the table gives: a registry built from
// specs shares the built-in one's cache.
TEST(LanguageTable, ALanguageFromItsSpecHasTheBuiltInVersion) {
    for (const auto& language : analysis::parse::LanguageRegistry::builtin().languages()) {
        const analysis::parse::Language given(language->spec());
        EXPECT_EQ(given.extractor_version(), language->extractor_version()) << language->id();
    }
}

} // namespace
} // namespace ulsp
