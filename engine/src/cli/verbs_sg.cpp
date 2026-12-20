// `ulsp sg` beyond search (plan 101 slice 21, F4): `--rewrite <template>`
// replaces every match (a diff with `--dry-run`, written otherwise; a file
// whose rewrite adds parse errors is refused and left alone, and one that
// cannot be replaced stops the rewrite before the first write), and
// `--rules <file>` runs a set of named patterns as a lint gate (exit 1 on
// any match). Both read the files as they are on disk now.
#include "cli/verbs.hpp"
#include "engine/core/shell_word.hpp"
#include "engine/edit/structural_rewrite.hpp"
#include "engine/edit/text_edit.hpp"
#include "engine/render/source_block.hpp"
#include "workspace/read_text.hpp"
#include "workspace/toml_lite.hpp"

#include <algorithm>
#include <iterator>
#include <optional>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;

/// `id` among the workspace's languages.
const analysis::parse::Language& language(Session& s, const std::string& id) {
    const auto* lang = s.languages()->find_by_name(id);
    if (lang == nullptr) {
        throw UsageError("no language named \"" + id + "\"",
                         "pass a language id such as typescript, python, go, rust, cpp");
    }
    return *lang;
}

std::unique_ptr<indexer::StructuralPattern> compile(const analysis::parse::Language& lang,
                                                    const std::string& pattern) {
    try {
        return std::make_unique<indexer::StructuralPattern>(lang, pattern);
    } catch (const indexer::PatternError& e) {
        throw UsageError(e.problem(), e.fix());
    }
}

/// Concatenation without temporaries.
template <class... Parts>
std::string join(const Parts&... parts) {
    std::string out;
    (out += ... += parts);
    return out;
}

std::string scope_prefix(std::string_view given) {
    const fs::path scope(given);
    if (scope.has_root_directory() || scope.has_root_name()) {
        throw UsageError("scope '" + std::string(given) + "' is absolute",
                         "name a directory relative to the workspace root, e.g. src/");
    }
    const auto normalized = scope.lexically_normal();
    if (!normalized.empty() && *normalized.begin() == "..") {
        throw UsageError("scope '" + std::string(given) + "' leaves the workspace",
                         "name a directory relative to the workspace root, e.g. src/");
    }
    std::string prefix = normalized.generic_string();
    while (prefix.ends_with('/')) {
        prefix.pop_back();
    }
    if (prefix == ".") {
        prefix.clear();
    }
    return prefix;
}

/// A prefix matches itself or a whole directory component.
bool inside(std::string_view path, std::string_view prefix) {
    return prefix.empty() || path == prefix ||
           (path.starts_with(prefix) && path[prefix.size()] == '/');
}

bool under(std::string_view path, const std::vector<std::string>& prefixes) {
    return prefixes.empty() || std::any_of(prefixes.begin(), prefixes.end(),
                                           [&](const auto& p) { return inside(path, p); });
}

/// Indexed files of `lang` under `prefixes`, with their text on disk now.
template <class F>
void each_file(const indexer::IndexSnapshot& snap, const fs::path& root,
               const analysis::parse::Language& lang, const std::vector<std::string>& paths,
               F&& fn) {
    std::vector<std::string> prefixes;
    prefixes.reserve(paths.size());
    std::ranges::transform(paths, std::back_inserter(prefixes), scope_prefix);
    for (const auto& rec : snap.files()) {
        if (!rec->extracted || rec->extracted->facts().language != lang.id() ||
            !under(rec->path, prefixes)) {
            continue;
        }
        if (const auto text = workspace::read_text_if_exists(root / rec->path)) {
            fn(rec->path, *text);
        }
    }
}

struct Rule {
    std::string id;
    std::string lang;
    std::string pattern;
    std::string message;
    std::vector<std::string> paths;
};

std::vector<Rule> read_rules(const std::string& text, const std::string& source) {
    const auto doc = workspace::toml::parse(text, source);
    std::vector<std::pair<unsigned, Rule>> rules;
    for (const auto& [name, table] : doc) {
        if (name.empty() && table.entries.empty()) {
            continue;
        }
        if (!name.starts_with("rule.")) {
            throw UsageError(
                join(source, ":", std::to_string(table.line), ": unknown table [", name, "]"),
                "declare each rule as [rule.<id>] with lang, pattern, message");
        }
        Rule rule{name.substr(5), {}, {}, {}, {}};
        for (const auto& [key, entry] : table.entries) {
            const std::string at = join(source, ":", std::to_string(entry.line), ": ");
            const auto* str = std::get_if<std::string>(&entry.value);
            if (key == "paths") {
                const auto* list = std::get_if<std::vector<std::string>>(&entry.value);
                if (list == nullptr) {
                    throw UsageError(join(at, name, ".paths is not an array of strings"),
                                     "write paths = [\"src/\"]");
                }
                rule.paths = *list;
            } else if ((key == "lang" || key == "pattern" || key == "message") && str != nullptr) {
                (key == "lang" ? rule.lang : key == "pattern" ? rule.pattern : rule.message) = *str;
            } else {
                throw UsageError(join(at, "unknown or mistyped key '", name, ".", key, "'"),
                                 "a rule takes lang, pattern, message (strings) and paths");
            }
        }
        if (rule.lang.empty() || rule.pattern.empty()) {
            throw UsageError(join(source, ":", std::to_string(table.line), ": [", name,
                                  "] needs lang and pattern"),
                             "add lang = \"typescript\" and pattern = \"console.log($X)\"");
        }
        rules.emplace_back(table.line, std::move(rule));
    }
    std::sort(rules.begin(), rules.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<Rule> out;
    out.reserve(rules.size());
    for (auto& [line, rule] : rules) {
        out.push_back(std::move(rule));
    }
    if (out.empty()) {
        throw UsageError(source + " declares no rules", "add a [rule.<id>] table");
    }
    return out;
}

} // namespace

Answer sg_rewrite(Session& s, const mcp::StructuralParams& params, const std::string& replacement,
                  const edit::ReplaceFault& fault) {
    const auto& lang = language(s, params.lang);
    const auto pattern = compile(lang, params.pattern);
    const auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    Session::require_fresh(*snap);
    const bool dry_run = s.args().has("--dry-run");

    struct Planned {
        std::string path;
        std::size_t replacements = 0;
        std::string diff;                  // a dry run's
        std::vector<edit::TextEdit> edits; // an apply's: rendered once written
    };

    std::vector<Planned> plan;
    std::vector<edit::Replacement> files; // of `plan`; a dry run holds no file's text
    std::vector<std::string> refused;
    std::string refused_text;
    try {
        each_file(
            *snap, s.root(), lang, params.paths,
            [&](const std::string& path, const std::string& text) {
                if (!pattern->may_match(text)) {
                    return; // no parse for a file without the pattern's literals
                }
                auto planned = edit::structural_rewrite(*pattern, replacement, text, {});
                if (planned.empty()) {
                    return;
                }
                std::string after = edit::apply_edits(text, planned);
                if (edit::syntax_error_count(lang, after) > edit::syntax_error_count(lang, text)) {
                    refused.push_back(path);
                    refused_text +=
                        "refused: " + path + " (the rewrite adds parse errors; left unchanged)\n";
                    return;
                }
                const std::size_t replacements = planned.size();
                if (dry_run) {
                    plan.push_back({path,
                                    replacements,
                                    edit::unified_diff(path, text, std::move(planned)),
                                    {}});
                } else {
                    plan.push_back({path, replacements, {}, std::move(planned)});
                    files.push_back({s.root() / path, text, std::move(after)});
                }
            });
    } catch (const indexer::PatternError& e) {
        throw UsageError(e.problem(), e.fix());
    }

    Answer a;
    a.exit = refused.empty() ? Exit::ok : Exit::verdict_false;
    const auto outcome = dry_run ? edit::ReplaceOutcome{} : edit::replace_files(files, fault);
    for (const auto& b : outcome.blocked) {
        refused.push_back(plan[b.file].path);
        refused_text +=
            "refused: " + plan[b.file].path + " (" + b.problem + "; fix: " + b.fix + ")\n";
        if (!b.drifted) {
            a.exit = Exit::internal;
        } else if (a.exit == Exit::ok) {
            a.exit = Exit::verdict_false;
        }
    }
    const std::size_t done = dry_run ? plan.size() : outcome.written;

    auto& d = s.doc();
    const auto changed = d.array();
    std::size_t replaced = 0;
    std::string diff;
    for (std::size_t i = 0; i < done; ++i) {
        d.push(changed, d.string(plan[i].path));
        replaced += plan[i].replacements;
        diff += dry_run
                    ? plan[i].diff
                    : edit::unified_diff(plan[i].path, files[i].before, std::move(plan[i].edits));
    }
    d.set(s.data(), "files", changed);
    d.set(s.data(), "replaced", d.integer(static_cast<std::int64_t>(replaced)));
    const auto refused_list = d.array();
    for (const auto& r : refused) {
        d.push(refused_list, d.string(r));
    }
    d.set(s.data(), "refused", refused_list);
    d.set(s.data(), "dry_run", d.boolean(dry_run));

    a.summary = std::to_string(replaced) + " replacements in " + std::to_string(done) + " files" +
                (dry_run ? " (dry run: nothing written)" : " (written)");
    std::string split;
    if (!outcome.blocked.empty()) {
        a.summary = "nothing was written: " + outcome.blocked.front().problem +
                    " (fix: " + outcome.blocked.front().fix + ")";
    } else if (outcome.failed) {
        a.exit = Exit::internal;
        a.summary = "wrote " + std::to_string(done) + " of " + std::to_string(plan.size()) +
                    " files, then " + outcome.failed->problem + " (fix: " + outcome.failed->fix +
                    ")";
        const auto not_written = d.array();
        for (std::size_t i = 0; i < plan.size(); ++i) {
            split += (i < done ? "written: " : "not written: ") + plan[i].path + "\n";
            if (i >= done) {
                d.push(not_written, d.string(plan[i].path));
            }
        }
        d.set(s.data(), "not_written", not_written);
    }
    a.text = diff + refused_text + split + a.summary + "\n";
    if (dry_run && replaced != 0) {
        a.next.push_back("rerun without --dry-run to write");
    }
    if (!dry_run && replaced != 0) {
        a.next.push_back("ulsp sync " + core::shell_word(s.root().string()));
    }
    return a;
}

Answer sg_rules(Session& s, const std::string& file) {
    const auto rules = read_rules(s.read_input(file), file);
    std::vector<std::pair<const Rule*, std::unique_ptr<indexer::StructuralPattern>>> compiled;
    compiled.reserve(rules.size());
    for (const auto& rule : rules) {
        compiled.emplace_back(&rule, compile(language(s, rule.lang), rule.pattern));
    }
    const auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    Session::require_fresh(*snap);
    auto& d = s.doc();
    const auto list = d.array();
    std::string text;
    std::size_t matches = 0;
    for (const auto& entry : compiled) {
        const Rule* rule = entry.first;
        const indexer::StructuralPattern& pattern = *entry.second;
        each_file(*snap, s.root(), language(s, rule->lang), rule->paths,
                  [&](const std::string& path, const std::string& source) {
                      if (!pattern.may_match(source)) {
                          return; // no parse for a file without the pattern's literals
                      }
                      const auto src = render::SourceFile::from_text(source);
                      for (const auto& m : pattern.find(source, SIZE_MAX, {})) {
                          ++matches;
                          const auto line = m.start_line + 1;
                          text += path + ":" + std::to_string(line) + ": " + rule->id +
                                  (rule->message.empty() ? "" : ": " + rule->message) + "\n    " +
                                  std::string(src.line(line)) + "\n";
                          const auto item = d.object();
                          d.set(item, "rule", d.string(rule->id));
                          d.set(item, "path", d.string(path));
                          d.set(item, "line", d.integer(line));
                          d.set(item, "message", d.string(rule->message));
                          d.push(list, item);
                      }
                  });
    }
    d.set(s.data(), "matches", list);
    Answer a;
    a.exit = matches == 0 ? Exit::ok : Exit::verdict_false;
    a.summary = std::to_string(matches) + " matches of " + std::to_string(rules.size()) + " rules";
    a.text = text + a.summary + "\n";
    return a;
}

} // namespace ulsp::cli
