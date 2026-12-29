// What an editor sends while somebody types: every official sample cut off at many places, and
// without one of its words or signs. What a grammar requires is missing in one of these, and
// tree-sitter reads through a missing node (parse/node_parts.hpp): the test is that the facts are
// extracted and the names told apart, whatever they are. 1.5.1 ended with `record Square(double` at
// the end of a Java file, and at `global $post;` where the function around it had no head yet.
#include "analysis/extract/definitions_around.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/local_names.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::analysis;

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

bool sample(const fs::path& path) {
    const auto name = path.filename().string();
    return !name.ends_with(".golden") && !name.ends_with(".txt");
}

std::vector<fs::path> samples() {
    std::vector<fs::path> out;
    for (const auto& language : fs::directory_iterator(ULSP_PLUGIN_SAMPLES)) {
        if (!language.is_directory() || language.path().filename() == "kinds") {
            continue;
        }
        std::ranges::copy_if(fs::directory_iterator(language.path()), std::back_inserter(out),
                             [](const fs::path& p) { return fs::is_regular_file(p) && sample(p); });
    }
    std::ranges::sort(out);
    return out;
}

void read_as(std::string_view language, std::string_view text) {
    const auto& languages = parse::LanguageRegistry::builtin();
    const auto* rules = languages.find(language);
    ASSERT_NE(rules, nullptr) << language;
    std::string words;
    std::string prose;
    extract::ExtractContext context;
    context.registry = &languages;
    context.words = &words;
    context.prose = &prose;
    const auto read = extract::extract_file_facts(*rules, text, context);
    ASSERT_TRUE(read.has_value());
    const auto& facts = read.value();
    // The definition around each place is the last that has it.
    std::vector<std::uint32_t> around(text.size(), extract::kNone);
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        const auto span = facts.defs.range[d].bytes;
        std::fill(around.begin() + span.begin, around.begin() + span.end, d);
    }
    const extract::DefinitionsAround by_search(facts.defs);
    for (std::uint32_t at = 0; at < around.size(); ++at) {
        ASSERT_EQ(by_search.at(at), around[at]) << "at byte " << at;
    }
    // And what the editor asks of it at every hover: which name is which variable's.
    if (const auto names = rules->names_query()) {
        const auto tree = parse::parse({.language = rules->ts_language(),
                                        .bytes = text,
                                        .old_tree = nullptr,
                                        .included_ranges = {}},
                                       {})
                              .value();
        parse::RunResult run;
        (void)parse::LocalNames::build(*names, ts_tree_root_node(tree.get()), text, {}, run);
    }
}

/// Where each word and each sign of `text` is.
std::vector<std::pair<std::size_t, std::size_t>> tokens(std::string_view text) {
    const auto word = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
    };
    std::vector<std::pair<std::size_t, std::size_t>> out;
    for (std::size_t at = 0; at < text.size();) {
        auto end = at + 1;
        while (word(text[at]) && end < text.size() && word(text[end])) {
            ++end;
        }
        if (std::isspace(static_cast<unsigned char>(text[at])) == 0) {
            out.emplace_back(at, end);
        }
        at = end;
    }
    return out;
}

class HalfTyped : public ::testing::TestWithParam<fs::path> {};

TEST_P(HalfTyped, ASampleIsReadWithAPartMissing) {
    constexpr std::size_t kEach = 40; // cut off, and as many without a word
    const auto language = GetParam().parent_path().filename().string();
    const auto text = read_file(GetParam());
    const auto all = tokens(text);
    ASSERT_FALSE(all.empty()) << "nothing was read of " << GetParam();
    read_as(language, text);
    for (std::size_t i = 0; i < std::min(kEach, all.size()); ++i) {
        const auto [begin, end] = all[i * all.size() / std::min(kEach, all.size())];
        SCOPED_TRACE("at byte " + std::to_string(begin));
        read_as(language, text.substr(0, end));
        read_as(language, text.substr(0, begin) + text.substr(end));
    }
}

INSTANTIATE_TEST_SUITE_P(Samples, HalfTyped, ::testing::ValuesIn(samples()), [](const auto& each) {
    auto name = each.param.parent_path().filename().string() + "_" + each.param.filename().string();
    std::ranges::replace_if(name, [](unsigned char c) { return std::isalnum(c) == 0; }, '_');
    return name;
});

// Found by the same, with all the words of all samples (some 60 000 files), in 1.5.1.
TEST(HalfTypedJava, AParameterOfARecordIsNotFinished) {
    read_as("java", "record Square(double Shape{Square{}{");
}

} // namespace
