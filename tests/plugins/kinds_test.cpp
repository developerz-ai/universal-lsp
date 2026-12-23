// The kinds and qualified names of every construct of every deep language, next to
// the construct: tests/plugins/kinds/<sample> says after `defs:` what is named on a
// line, and nothing may be named on a line that does not say so. Both are part of a
// symbol's key (ADR 0009, 0025): a line changed here is a handle changed for
// everyone who stored one. There is nothing to regenerate, on purpose.
#include "analysis/extract/file_facts.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/core/arena.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::analysis;
using extract::DefKind;
using extract::FileFacts;
using extract::kNone;
using extract::to_string;

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

FileFacts facts_of(const fs::path& file, const std::string& source) {
    const auto& registry = parse::LanguageRegistry::builtin();
    const auto* language = registry.detect(file.filename().string(), source);
    EXPECT_NE(language, nullptr) << file;
    const ulsp::core::ArenaScope scope;
    return extract::extract_file_facts(
               *language, source,
               {.registry = &registry, .stop = {}, .scratch = scope.resource(), .skip = {}})
        .value();
}

std::vector<fs::path> samples() {
    std::vector<fs::path> out;
    for (const auto& e : fs::directory_iterator(ULSP_KIND_SAMPLES)) {
        out.push_back(e.path());
    }
    std::ranges::sort(out);
    return out;
}

/// 1-based line -> `kind name | kind name`, as the sample states it.
std::map<std::uint32_t, std::string> stated(const std::string& source) {
    constexpr std::string_view mark = "defs: ";
    std::map<std::uint32_t, std::string> out;
    std::istringstream in(source);
    std::string line;
    for (std::uint32_t n = 1; std::getline(in, line); ++n) {
        if (const auto at = line.find(mark); at != std::string::npos) {
            out[n] = line.substr(at + mark.size());
        }
    }
    return out;
}

std::map<std::uint32_t, std::string> found(const FileFacts& f) {
    std::map<std::uint32_t, std::string> out;
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        auto& line = out[f.defs.name_range[d].start_line + 1];
        line += (line.empty() ? "" : " | ") + std::string(to_string(f.defs.kind[d])) + " " +
                std::string(f.str(f.defs.qualified_name[d]));
    }
    return out;
}

class KindSamples : public ::testing::TestWithParam<std::string> {
protected:
    fs::path path() const { return fs::path(ULSP_KIND_SAMPLES) / GetParam(); }
};

TEST_P(KindSamples, EachConstructHasItsKindAndItsName) {
    const auto source = read_file(path());
    const auto facts = facts_of(path(), source);
    EXPECT_FALSE(facts.syntax_errors);
    const auto want = stated(source);
    const auto got = found(facts);
    std::string wrong;
    std::set<std::uint32_t> lines;
    for (const auto* side : {&want, &got}) {
        for (const auto& [line, text] : *side) {
            lines.insert(line);
        }
    }
    for (const auto line : lines) {
        const auto w = want.contains(line) ? want.at(line) : "nothing";
        const auto g = got.contains(line) ? got.at(line) : "nothing";
        if (w != g) {
            wrong.append("  ").append(GetParam()).append(":").append(std::to_string(line));
            wrong.append(" is ").append(g).append("\n    not ").append(w).append("\n");
        }
    }
    EXPECT_EQ(wrong, "") << "a kind and a qualified name are part of stored handles: ADR 0025";
}

INSTANTIATE_TEST_SUITE_P(Languages, KindSamples,
                         ::testing::Values("kinds.c", "kinds.cpp", "Kinds.cs", "kinds.ex",
                                           "kinds.go", "Kinds.hs", "Kinds.java", "kinds.js",
                                           "Kinds.kt", "kinds.lua", "kinds.php", "kinds.py",
                                           "kinds.rb", "kinds.rs", "Kinds.swift", "kinds.ts"),
                         [](const auto& param_info) {
                             auto name = param_info.param;
                             std::ranges::replace(name, '.', '_');
                             return name;
                         });

TEST(Kinds, EverySampleIsTestedAndEveryKindHasOne) {
    std::set<std::string> kinds;
    std::size_t tested = 0;
    for (const auto& sample : samples()) {
        ++tested;
        for (const auto& [line, text] : stated(read_file(sample))) {
            std::istringstream words(text);
            for (std::string kind, name, bar; words >> kind; words >> bar) {
                kinds.insert(kind);
                std::getline(words, name, '|');
                words.putback('|');
            }
        }
    }
    EXPECT_EQ(tested, 16U) << "add the sample to the suite above";
    for (const auto name : ulsp::plugin::definition_kind_names) {
        if (name != "section" && name != "route") { // Markdown's; the plugins' route samples
            EXPECT_TRUE(kinds.contains(std::string(name))) << "no sample has a " << name;
        }
    }
}

/// The segments of a qualified name, whatever joins them.
std::vector<std::string> segments(std::string_view qualified) {
    std::vector<std::string> out(1);
    std::size_t depth = 0; // in `Stack<a::b>`
    for (const char c : qualified) {
        depth += c == '<' ? 1U : 0U;
        depth -= c == '>' && depth != 0 ? 1U : 0U;
        if (depth == 0 && (c == ':' || c == '.' || c == '\\')) {
            if (!out.back().empty()) {
                out.emplace_back();
            }
        } else {
            out.back() += c;
        }
    }
    return out;
}

/// Over every sample of every plugin, not only the ones written for this.
TEST(Kinds, HoldInEveryPluginSample) {
    std::size_t seen = 0;
    for (const auto& e : fs::recursive_directory_iterator(ULSP_PLUGIN_SAMPLES)) {
        const auto extension = e.path().extension();
        if (!e.is_regular_file() || extension == ".golden" ||
            e.path().parent_path() == ULSP_PLUGIN_SAMPLES) {
            continue;
        }
        const auto facts = facts_of(e.path(), read_file(e.path()));
        const auto& defs = facts.defs;
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            const auto qualified = facts.str(defs.qualified_name[d]);
            const auto where = e.path().string() + ":" +
                               std::to_string(defs.range[d].start_line + 1) + " " +
                               std::string(to_string(defs.kind[d])) + " " + std::string(qualified);
            const auto parent = defs.parent[d];
            const auto around = parent == kNone ? DefKind::module : defs.kind[parent];
            ++seen;
            if (defs.kind[d] == DefKind::enum_member) {
                EXPECT_EQ(around, DefKind::enum_) << where << ": a member of what enum?";
            }
            if (around == DefKind::enum_) {
                EXPECT_NE(defs.kind[d], DefKind::type) << where;
            }
            // Elixir has functions only, a protocol's too; a C++ friend is no member.
            if (defs.kind[d] == DefKind::function && facts.language != "elixir" &&
                facts.language != "cpp") {
                EXPECT_FALSE(extract::names_type(around)) << where << ": a type's is a method";
            }
            const auto parts = segments(qualified);
            // A constructor has its type's name; a declared function may repeat its own.
            if (defs.kind[d] != DefKind::method && defs.kind[d] != DefKind::route &&
                defs.kind[d] != DefKind::section && parts.size() > 1) {
                EXPECT_NE(parts[parts.size() - 1], parts[parts.size() - 2]) << where;
            }
        }
    }
    EXPECT_GT(seen, 1000U);
}

/// What has to answer for each kind does so in a switch with no `default`: a kind
/// added to the list does not compile until each says what it is. This is what the
/// compiler cannot see: that one name means one kind in every place it is spelled.
TEST(Kinds, OneNameEverywhere) {
    const auto& names = ulsp::plugin::definition_kind_names;
    EXPECT_EQ(std::set(names.begin(), names.end()).size(), names.size());
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto kind = static_cast<DefKind>(i);
        EXPECT_EQ(extract::to_string(kind), names[i]);
        EXPECT_EQ(extract::def_kind_named(names[i]), kind);
        EXPECT_EQ(extract::def_kind_from_capture(names[i]), kind);
        EXPECT_EQ(graph::to_string(graph::node_kind(kind)), names[i]);
        EXPECT_EQ(graph::def_kind(graph::node_kind(kind)), kind);
    }
    EXPECT_EQ(graph::to_string(graph::NodeKind::file), "file");
    EXPECT_EQ(extract::def_kind_named("trait"), std::nullopt);
}

TEST(Kinds, TheDocsTableHasARowForEach) {
    const auto page = read_file(ULSP_KINDS_DOC);
    for (const auto name : ulsp::plugin::definition_kind_names) {
        EXPECT_NE(page.find("\n| `" + std::string(name) + "`"), std::string::npos)
            << "docs/plugins/kinds.md has no row for " << name;
    }
}

} // namespace
