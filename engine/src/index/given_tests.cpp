#include "index/given_tests.hpp"

#include "index/workspace_words.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <set>
#include <utility>

namespace ulsp::indexer {
namespace {

/// The nearest directory above `path` that is a suite's, with its slash.
std::optional<std::string_view> suite_of(std::string_view path) {
    for (auto end = path.rfind('/'); end != std::string_view::npos;) {
        const auto before = end == 0 ? std::string_view::npos : path.rfind('/', end - 1);
        const auto name = path.substr(before + 1, end - before - 1); // npos + 1 is 0
        if (name == "test" || name == "tests" || name == "spec") {
            return path.substr(0, end + 1);
        }
        end = before;
    }
    return std::nullopt;
}

} // namespace

GivenTests::GivenTests(const IndexSnapshot& snap, const TestFiles& tests)
    : snap_(snap), tests_(tests) {
    std::set<std::string, std::less<>> languages;
    for (const auto& record : snap.files()) {
        if (record->is_config() || languages.contains(record->language())) {
            continue;
        }
        const std::string language(*languages.emplace(record->language()).first);
        const auto* plugin = snap.languages().find_by_name(language);
        if (plugin == nullptr) {
            continue;
        }
        for (const auto& given : plugin->spec().tests.given) {
            Rule rule{
                .language = language, .files = {}, .functions = given.functions, .to = given.to};
            for (const std::string& line : given.files) {
                if (auto pattern = workspace::PathPattern::parse(line, "")) {
                    rule.files.add(std::move(*pattern));
                }
            }
            rules_.push_back(std::move(rule));
        }
    }
}

std::vector<std::uint32_t> GivenTests::of_file(std::uint32_t file) const {
    const std::string& path = snap_.files()[file]->path;
    std::vector<std::uint32_t> out;
    for (const Rule& rule : rules_) {
        if (rule.files.match(path, false).value_or(false)) {
            add(rule, path, out);
        }
    }
    return out;
}

std::vector<std::uint32_t> GivenTests::of_function(analysis::index::Row row) const {
    const auto& t = snap_.symbols();
    std::vector<std::uint32_t> out;
    for (const Rule& rule : rules_) {
        if (rule.language == t.language(row) && analysis::graph::callable(t.kind[row]) &&
            std::ranges::find(rule.functions, t.name(row)) != rule.functions.end()) {
            add(rule, snap_.files()[snap_.row_file(row)]->path, out);
        }
    }
    return out;
}

void GivenTests::add(const Rule& rule, std::string_view path,
                     std::vector<std::uint32_t>& out) const {
    const auto scope = rule.to == plugin::GivenTo::suite ? suite_of(path)
                       : rule.to == plugin::GivenTo::all
                           ? std::optional(std::string_view())
                           : std::optional(path.substr(0, path.rfind('/') + 1));
    if (!scope) {
        return;
    }
    std::ranges::copy_if(tests_of(rule.language), std::back_inserter(out),
                         [&](auto file) { return snap_.files()[file]->path.starts_with(*scope); });
}

const std::vector<std::uint32_t>& GivenTests::tests_of(std::string_view language) const {
    const auto [known, fresh] = by_speech_.try_emplace(std::string(speech(language)));
    for (std::uint32_t file = 0; fresh && file < snap_.files().size(); ++file) {
        if (speech(snap_.files()[file]->language()) == known->first && tests_.runs(file)) {
            known->second.push_back(file);
        }
    }
    return known->second;
}

} // namespace ulsp::indexer
