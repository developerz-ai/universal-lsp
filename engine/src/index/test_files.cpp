#include "index/test_files.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/index/symbol_table.hpp"
#include "analysis/parse/time_limit.hpp"
#include "engine/core/beneath.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/extract_job.hpp"
#include "engine/workspace/defaults.hpp"
#include "index/large_text.hpp"
#include "index/name_pages.hpp"
#include "index/name_subject.hpp"
#include "index/parse_budget.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <ranges>
#include <system_error>
#include <utility>

namespace ulsp::indexer {
namespace {

constexpr std::size_t prefix_bytes = 8192;
constexpr std::size_t prefix_opens = 64;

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

} // namespace

std::optional<bool> TestFiles::declared(std::uint32_t file) const {
    const auto& record = *snap_.files()[file];
    auto result = declared(record.path, record.language());
    if (result && record.is_config()) {
        return false;
    }
    return result;
}

std::optional<bool> TestFiles::declared(std::string_view path, std::string_view language) const {
    auto rules = declared_.find(language);
    if (rules == declared_.end()) {
        std::optional<workspace::IgnoreRules> compiled;
        const auto* plugin = snap_.languages().find_by_name(language);
        if (const auto* lines = plugin == nullptr ? nullptr : &plugin->spec().tests.files;
            lines != nullptr && *lines) {
            workspace::IgnoreRules& rule = compiled.emplace();
            for (const std::string& line : **lines) {
                if (auto pattern = workspace::PathPattern::parse(line, "")) {
                    rule.add(std::move(*pattern));
                }
            }
        }
        rules = declared_.emplace(language, std::move(compiled)).first;
    }
    const auto& matching = rules->second;
    if (!matching) {
        return std::nullopt;
    }
    return matching->match(path, false).value_or(false);
}

bool TestFiles::by_path(std::uint32_t file) const {
    auto& known = by_path_[file];
    if (known == Known::unasked) {
        const std::string& path = snap_.files()[file]->path;
        const auto says = declared(file);
        const bool is = says ? *says || analysis::index::in_test_directory(path)
                             : analysis::index::test_path(path);
        known = is ? Known::yes : Known::no;
    }
    return known == Known::yes;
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

bool TestFiles::built_with(std::uint32_t file) const {
    const auto& record = *snap_.files()[file];
    return built_with(record.path, record.language());
}

bool TestFiles::built_with(std::string_view path, std::string_view language) const {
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
    auto& known = runs_by_path_[file];
    if (known == Known::unasked) {
        const auto& record = *snap_.files()[file];
        const auto says = declared(file);
        const bool runs = says ? *says
                               : !record.is_config() && by_path(file) &&
                                     rule(record.language()) != Rule::no_code && !built_with(file);
        known = runs ? Known::yes : Known::no;
    }
    return known == Known::yes;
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

std::vector<std::string> TestFiles::others(const std::function<bool(std::uint32_t)>& fn) const {
    std::vector<std::string> out;
    for (std::uint32_t file = 0; file < snap_.files().size(); ++file) { // in the order of paths
        const auto& record = *snap_.files()[file];
        if (!record.is_config() && by_path(file) && !runs(file) &&
            rule(record.language()) != Rule::no_code && !built_with(file) && fn(file)) {
            out.push_back(record.path);
        }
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
    if (!analysis::index::test_path(path) || snap_.file_index(path)) {
        return false;
    }
    using std::filesystem::file_type;
    const auto relative = core::path_from_utf8(path);
    std::error_code error;
    const auto entry = std::filesystem::symlink_status(root / relative, error).type();
    if (!core::stays_beneath(root, relative) ||
        (entry != file_type::regular && entry != file_type::symlink)) {
        return false;
    }
    const auto text = core::MappedFile::prefix_beneath(root, relative, prefix_bytes);
    if (text && workspace::looks_binary(text.value())) {
        return false; // a picture
    }
    const auto* language =
        snap_.languages().detect(path, text ? std::string_view(text.value()) : "");
    return language == nullptr || rule(language->id()) != Rule::no_code;
}

bool TestFiles::plausible_test(std::string_view path, std::string_view language) const {
    return (language.empty() && analysis::index::test_path(path)) ||
           (rule(language) != Rule::no_code && !built_with(path, language) &&
            (rule(language) == Rule::has ||
             declared(path, language).value_or(analysis::index::test_path(path))));
}

std::vector<TestFiles::Candidate> TestFiles::over_limit(const std::filesystem::path& root,
                                                        const std::function<bool()>& expired,
                                                        std::stop_token stop) const {
    std::vector<Candidate> out;
    if (!snap_.status().over_limit) {
        return out;
    }
    std::size_t opens = 0;
    // For all of them: a text that is cut off is what error recovery can take for ever on. Those
    // it is not enough for are candidates that nobody searched.
    const analysis::parse::TimeLimit limit(kNamesTime);
    const auto can_read = [&] {
        return !stop.stop_requested() && !limit.over() && (!expired || !expired());
    };
    for (const auto& file : *snap_.status().over_limit) {
        const auto detect = [&](std::string_view text) {
            return detect_language(snap_.languages(), file.path, file.language_override, text);
        };
        const auto* plugin = detect({});
        if (!plausible_test(file.path, plugin ? plugin->id() : std::string_view{})) {
            continue;
        }
        Candidate candidate{file.path, {}};
        if (!root.empty() && opens < prefix_opens && can_read()) {
            ++opens;
            auto read = core::MappedFile::prefix_beneath(root, core::path_from_utf8(file.path),
                                                         prefix_bytes);
            if (read) {
                candidate.prefix = std::move(read.value());
                if (workspace::looks_binary(candidate.prefix)) {
                    out.push_back({file.path, {}, false, true});
                    continue;
                }
                plugin = detect(candidate.prefix);
            }
        }
        candidate.unknown = plugin == nullptr;
        if (candidate.unknown && !candidate.prefix.empty()) {
            continue; // data beside the tests: below the limit it would be in no index either
        }
        if (plugin != nullptr) {
            const auto language = plugin->id();
            if (!plausible_test(file.path, language)) {
                continue;
            }
            candidate.runnable =
                declared(file.path, language).value_or(analysis::index::test_path(file.path));
            candidate.non_test = !candidate.runnable && rule(language) != Rule::has;
            if (!candidate.runnable && rule(language) == Rule::has && !candidate.prefix.empty() &&
                can_read()) {
                analysis::extract::ExtractContext context{};
                context.registry = &snap_.languages();
                context.stop = stop;
                const auto facts =
                    analysis::extract::extract_file_facts(*plugin, candidate.prefix, context);
                if (facts && can_read()) {
                    candidate.runnable =
                        std::ranges::any_of(facts.value().tests.kind, analysis::extract::runs);
                    candidate.non_test = !candidate.runnable;
                }
            }
        }
        out.push_back(std::move(candidate));
    }
    return out;
}

void TestFiles::search(const std::filesystem::path& root, std::span<const std::string_view> names,
                       std::vector<Candidate>& candidates, const std::function<bool()>& expired,
                       std::stop_token stop) {
    if (names.empty()) {
        return;
    }
    const AskedWords asked(names);
    const analysis::parse::TimeLimit limit(kNamesTime); // for all of them, as in over_limit()
    const auto go_on = [&] {
        return !stop.stop_requested() && !limit.over() && (!expired || !expired());
    };
    for (Candidate& each : candidates) {
        if (each.prefix.empty()) {
            continue;
        }
        NamesInPieces text(asked, names);
        each.searched = read_in_blocks(root, core::path_from_utf8(each.path), text, go_on);
        if (!each.searched) {
            text.begin_anew();
            static_cast<void>(text.add(each.prefix, false));
        }
        each.written = text.written();
    }
}

bool TestFiles::Candidate::mentions(std::span<const std::string_view> names) const {
    return std::ranges::any_of(
        written, [&](std::string_view name) { return std::ranges::binary_search(names, name); });
}

namespace {

/// Sorts `names` and leaves each once.
std::vector<std::string_view> each_once(std::vector<std::string_view> names) {
    std::ranges::sort(names);
    const auto again = std::ranges::unique(names);
    names.erase(again.begin(), again.end());
    if (!names.empty() && names.front().empty()) {
        names.erase(names.begin());
    }
    return names;
}

/// What code loads the file at `path` by. One of Go comes with its package.
std::string_view loaded_as(std::string_view path, bool go) {
    constexpr std::array<std::string_view, 4> of_the_directory{"__init__", "index", "init", "mod"};
    const auto begin = path.rfind('/') + 1; // npos + 1 is 0
    const auto name = path.substr(begin);
    const auto dot = name.rfind('.');
    const auto stem = name.substr(0, dot == 0 ? name.npos : dot);
    if (begin == 0 ||
        !(go || std::ranges::find(of_the_directory, stem) != of_the_directory.end())) {
        return stem;
    }
    const auto directory = path.substr(0, begin - 1);
    return directory.substr(directory.rfind('/') + 1);
}

} // namespace

std::vector<std::string_view> names_to_look_for(const IndexSnapshot& snap,
                                                std::span<const std::uint32_t> nodes) {
    const auto& t = snap.symbols();
    std::vector<std::string_view> out;
    for (const auto node : nodes) {
        const auto row = snap.graph().ref(node).row;
        if (row == kNoIndex) {
            continue;
        }
        out.push_back(t.name(row));
        if (const auto type = type_of_member(snap, row);
            type != analysis::index::SymbolTable::kNoRow) {
            out.push_back(t.name(type));
        }
    }
    return each_once(std::move(out));
}

std::vector<std::string_view> files_to_look_for(const IndexSnapshot& snap,
                                                std::span<const std::uint32_t> nodes) {
    std::vector<std::string_view> out;
    for (const auto node : nodes) {
        if (const auto& ref = snap.graph().ref(node); ref.row == kNoIndex) {
            const auto& record = *snap.files()[ref.file];
            out.push_back(loaded_as(record.path, record.language() == "go"));
        }
    }
    return each_once(std::move(out));
}

std::vector<std::string_view> both_of(std::span<const std::string_view> a,
                                      std::span<const std::string_view> b) {
    std::vector<std::string_view> out(a.begin(), a.end());
    out.insert(out.end(), b.begin(), b.end());
    return each_once(std::move(out));
}

} // namespace ulsp::indexer
