#include "index/test_files.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/index/symbol_table.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/stdio.hpp"
#include "engine/workspace/defaults.hpp"
#include "engine/workspace/gitignore.hpp"
#include "index/name_pages.hpp"
#include "index/workspace_words.hpp"

#include <ranges>
#include <set>
#include <span>
#include <system_error>

namespace ulsp::indexer {
namespace {

/// Whether the facts query has the capture `@test`, outside its comments.
bool marks_tests(std::string_view query) {
    constexpr std::string_view mark = "@test";
    for (auto at = query.find(mark); at != std::string_view::npos; at = query.find(mark, at + 1)) {
        const auto end = at + mark.size();
        const bool whole = end == query.size() ||
                           (query[end] != '.' && query[end] != '_' &&
                            !analysis::extract::kNameBytes[static_cast<unsigned char>(query[end])]);
        const auto line = query.rfind('\n', at);
        const auto first = line == std::string_view::npos ? 0 : line + 1;
        if (whole && query.substr(first, at - first).find(';') == std::string_view::npos) {
            return true;
        }
    }
    return false;
}

std::span<const plugin::FixtureRule> fixture_rules(const IndexSnapshot& snap, std::uint32_t file) {
    const auto& record = *snap.files()[file];
    const auto* language = snap.languages().find_by_name(record.language());
    if (record.is_config() || language == nullptr) {
        return {};
    }
    return language->spec().fixtures;
}

bool matches_fixture(const plugin::FixtureRule& rule, std::string_view path) {
    return std::ranges::any_of(rule.files, [&](const std::string& glob) {
        const auto pattern = workspace::PathPattern::parse(glob, "");
        return pattern && !pattern->negated() && pattern->matches(path, false);
    });
}

// An empty directory anchor is the workspace root. An empty suite anchor is unusable.
std::string_view fixture_anchor(const IndexSnapshot& snap, std::string_view language,
                                std::string_view path, const plugin::FixtureRule& rule) {
    const auto slash = path.rfind('/');
    auto parent = slash == std::string_view::npos ? std::string_view() : path.substr(0, slash);
    if (rule.scope == plugin::FixtureScope::suite) {
        std::string_view anchor;
        const auto* plugin = snap.languages().find_by_name(language);
        while (!parent.empty()) {
            const auto begin = parent.rfind('/') + 1;
            if (std::ranges::find(rule.suites, parent.substr(begin)) != rule.suites.end()) {
                anchor = parent;
            }
            // A plain test/ subfolder is not a project. A declared build file is.
            if (plugin != nullptr &&
                std::ranges::any_of(plugin->spec().file_names, [&](const std::string& name) {
                    return snap.file_index(std::string(parent) + "/" + name).has_value();
                })) {
                break;
            }
            parent = begin == 0 ? std::string_view() : parent.substr(0, begin - 1);
        }
        return anchor;
    }
    return parent;
}

} // namespace

bool fixture_declared(const IndexSnapshot& snap, std::uint32_t file) {
    // Outside test paths only a standalone helper name establishes framework loading.
    // A directory glob such as **/support/** also matches application code.
    const auto& path = snap.files()[file]->path;
    return std::ranges::any_of(fixture_rules(snap, file), [&](const plugin::FixtureRule& rule) {
        return matches_fixture(rule, std::string_view(path).substr(path.rfind('/') + 1));
    });
}

bool TestFiles::by_path(std::string_view path) {
    return analysis::index::test_path(path);
}

TestFiles::Rule TestFiles::rule(std::string_view language) const {
    if (const auto known = rules_.find(language); known != rules_.end()) {
        return known->second;
    }
    const auto* plugin = snap_.languages().find_by_name(language);
    Rule rule = Rule::none;
    if (plugin != nullptr && marks_tests(plugin->sources().facts)) {
        rule = Rule::has;
    } else if (is_data(language) || analysis::extract::is_page(language) || language == "make" ||
               language == "cmake" || speech(language) == speech("css")) {
        rule = Rule::no_code;
    }
    return rules_.emplace(language, rule).first->second;
}

bool TestFiles::built_with(std::string_view language, std::string_view path) const {
    const auto* plugin = snap_.languages().find_by_name(language);
    return plugin != nullptr &&
           std::ranges::any_of(plugin->spec().file_names, [&](const std::string& name) {
               return name == path.substr(path.rfind('/') + 1);
           });
}

bool TestFiles::runs(std::uint32_t file) const {
    return has(file) || runs_by_path(file);
}

bool TestFiles::runs_by_path(std::uint32_t file) const {
    const auto& record = *snap_.files()[file];
    return !record.is_config() && by_path(file) && rule(record.language()) != Rule::no_code &&
           !built_with(record.language(), record.path);
}

bool TestFiles::covers(std::uint32_t file, analysis::index::Row row) const {
    if (by_path(file)) {
        return runs(file);
    }
    const auto& parent = snap_.symbols().parent;
    return any(file, [&](std::uint32_t test) {
        if (test == kNoIndex) {
            return true;
        }
        const auto around = snap_.graph().ref(test).row;
        for (auto at = row; at != kNoIndex; at = parent[at]) {
            if (at == around) {
                return true;
            }
        }
        return false;
    });
}

bool TestFiles::any_runs() const {
    const auto files =
        std::views::iota(std::uint32_t{0}, static_cast<std::uint32_t>(snap_.files().size()));
    // What the index has of each is a bit; a path is some hundred steps, and the last resort.
    return std::ranges::any_of(files, [&](std::uint32_t file) { return has(file); }) ||
           std::ranges::any_of(files, [&](std::uint32_t file) { return runs_by_path(file); });
}

std::vector<std::string> TestFiles::all() const {
    std::vector<std::string> out;
    for (std::uint32_t file = 0; file < snap_.files().size(); ++file) { // in the order of paths
        if (runs(file)) {
            out.push_back(snap_.files()[file]->path);
        }
    }
    return out;
}

const std::vector<std::string>& TestFiles::fixture_scopes(std::uint32_t file) const {
    const auto [at, fresh] = fixture_scopes_.try_emplace(file);
    if (!fresh) {
        return at->second;
    }
    const auto& path = snap_.files()[file]->path;
    for (const auto& rule : fixture_rules(snap_, file)) {
        if (matches_fixture(rule, path)) {
            const auto anchor = fixture_anchor(snap_, snap_.files()[file]->language(), path, rule);
            if (rule.scope == plugin::FixtureScope::directory || !anchor.empty()) {
                at->second.emplace_back(anchor);
            }
        }
    }
    std::ranges::sort(at->second);
    at->second.erase(std::unique(at->second.begin(), at->second.end()), at->second.end());
    return at->second;
}

bool TestFiles::fixture(std::uint32_t file) const {
    return !fixture_scopes(file).empty();
}

std::vector<bool> TestFiles::fixture_tests(const std::vector<bool>& touched) const {
    using Anchors = std::map<const plugin::FixtureRule*, std::set<std::string_view>>;
    std::map<std::string_view, Anchors, std::less<>> scopes;
    for (std::uint32_t file = 0; file < touched.size(); ++file) {
        if (touched[file] && fixture(file)) {
            const auto& record = *snap_.files()[file];
            for (const auto& rule : fixture_rules(snap_, file)) {
                if (matches_fixture(rule, record.path)) {
                    const auto anchor = fixture_anchor(snap_, record.language(), record.path, rule);
                    if (rule.scope == plugin::FixtureScope::directory || !anchor.empty()) {
                        scopes[record.language()][&rule].insert(anchor);
                    }
                }
            }
        }
    }
    if (scopes.empty()) {
        return {};
    }
    std::vector<bool> out(snap_.files().size(), false);
    for (std::uint32_t file = 0; file < out.size(); ++file) {
        const auto& record = *snap_.files()[file];
        const auto found = scopes.find(record.language());
        out[file] =
            found != scopes.end() &&
            std::ranges::any_of(
                found->second,
                [&](const auto& scoped) {
                    const auto& [rule, anchors] = scoped;
                    if (rule->scope == plugin::FixtureScope::suite) {
                        return anchors.contains(
                            fixture_anchor(snap_, record.language(), record.path, *rule));
                    }
                    const std::string_view path = record.path;
                    return std::ranges::any_of(anchors, [&](std::string_view anchor) {
                        return anchor.empty() || (path.starts_with(anchor) &&
                                                  path.substr(anchor.size()).starts_with('/'));
                    });
                }) &&
            runs(file);
    }
    return out;
}

std::vector<std::string> TestFiles::languages_without_a_rule() const {
    for (const auto& record : snap_.files()) {
        if (!record->is_config()) {
            static_cast<void>(rule(record->language()));
        }
    }
    std::vector<std::string> out;
    for (const auto& [language, rule] : rules_) {
        if (rule == Rule::none) {
            out.push_back(language);
        }
    }
    return out;
}

bool TestFiles::may_be_unseen(const std::filesystem::path& root, const std::string& path) const {
    if (!by_path(path) || snap_.file_index(path)) {
        return false;
    }
    const auto file = root / core::path_from_utf8(path);
    std::error_code error;
    if (!std::filesystem::is_regular_file(file, error)) {
        return false;
    }
    const auto text = core::read_file(file);
    if (text && workspace::looks_binary(*text)) {
        return false; // a picture
    }
    const auto* language = snap_.languages().detect(path, text ? std::string_view(*text) : "");
    return language == nullptr || rule(language->id()) != Rule::no_code;
}

} // namespace ulsp::indexer
