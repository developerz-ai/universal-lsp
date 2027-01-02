// `ulsp sg` beyond search (plan 101 slice 21, F4): `--rewrite <template>`
// replaces every match (a diff with `--dry-run`, written otherwise; a file
// whose rewrite adds parse errors is refused and left alone, and one that
// cannot be replaced stops the rewrite and leaves every file as it was), and
// `--rules <file>` runs a set of named patterns as a lint gate (exit 1 on
// any match). Both read the files as they are on disk now.
#include "cli/verbs.hpp"
#include "engine/core/count.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/shell_word.hpp"
#include "engine/edit/move_files.hpp"
#include "engine/edit/structural_rewrite.hpp"
#include "engine/edit/text_edit.hpp"
#include "engine/index/path_scope.hpp"
#include "engine/render/source_block.hpp"
#include "workspace/read_text.hpp"
#include "workspace/toml_lite.hpp"

#include <algorithm>
#include <iterator>
#include <numeric>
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

/// The files `paths` name. A wrong one is the command line's to put right, or that of the
/// rules file it gave; `whose` says which rule.
indexer::PathScope scope_of(const Session& s, const indexer::IndexSnapshot& snap,
                            const std::vector<std::string>& paths, const std::string& whose = {}) {
    try {
        indexer::PathScope scope(s.root(), paths);
        scope.require_files(snap);
        return scope;
    } catch (const indexer::PathScopeError& e) {
        throw UsageError(whose + e.problem(), e.fix());
    }
}

/// Indexed files of `lang` in `scope`, with their text on disk now.
template <class F>
void each_file(const indexer::IndexSnapshot& snap, const fs::path& root,
               const analysis::parse::Language& lang, const indexer::PathScope& scope, F&& fn) {
    for (const auto& rec : snap.files()) {
        if (!rec->extracted || rec->extracted->facts().language != lang.id() ||
            !scope.covers(rec->path)) {
            continue;
        }
        if (const auto text = workspace::read_text_beneath(root, core::path_from_utf8(rec->path))) {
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
    const auto doc = named_input([&] { return workspace::toml::parse(text, source); });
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

/// What a call that was killed had out of its place and this one has put back, before anything
/// else. The files are on the disk again whatever becomes of the rewrite, so a refusal of it has
/// them too: `data.put_back`.
struct PutBack {
    std::vector<std::string> paths;

    void set(rpc::MutDoc& d, rpc::MutVal data) const {
        if (!paths.empty()) {
            const auto list = d.array();
            for (const auto& path : paths) {
                d.push(list, d.string(path));
            }
            d.set(data, "put_back", list);
        }
    }

    /// `e`, which ended the rewrite, as an answer that has them.
    VerbFailure after(const core::Error& e) const {
        const auto* failure = dynamic_cast<const VerbFailure*>(&e);
        return {exit_of(e),
                e.problem(),
                e.fix(),
                failure == nullptr ? std::vector<std::string>{} : failure->next(),
                {{}, [back = *this](rpc::MutDoc& d, rpc::MutVal data) { back.set(d, data); }}};
    }
};

/// Does that, and says it at once: no error after it can keep it from being told.
PutBack put_back_stopped(const Session& s) {
    const auto& root = s.root();
    const auto stopped = edit::put_back_stopped(root);
    PutBack out;
    for (const auto& path : stopped.back) {
        out.paths.push_back(core::path_beneath(root, path));
        (s.json() ? s.env().err : s.env().out)
            << "put back: " << out.paths.back()
            << " (a call that was stopped had it out of its place)\n";
    }
    if (!stopped.stuck.empty()) {
        throw out.after(
            VerbFailure(Exit::internal,
                        "nothing was written: a call that was stopped, or one in another "
                        "container, has a file out of its place in " +
                            core::path_beneath(root, stopped.stuck.front()) + "/",
                        "see that no call is at work there, and move it back by hand"));
    }
    return out;
}

Answer rewrite(Session& s, const mcp::StructuralParams& params, const std::string& replacement,
               const edit::ReplaceFault& fault, const analysis::parse::Language& lang,
               const indexer::StructuralPattern& pattern) {
    const bool dry_run = s.args().has("--dry-run");
    const auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    Session::require_fresh(*snap);
    const auto scope = scope_of(s, *snap, params.paths);

    struct Planned {
        std::string path;
        std::size_t replacements = 0;
        std::string diff;                  // a dry run's
        std::vector<edit::TextEdit> edits; // an apply's: rendered once written
    };

    std::vector<Planned> plan;
    std::vector<edit::Replacement> files; // of `plan`; a dry run holds no file's text

    struct Refused {
        std::string path;
        std::string reason;
    };

    std::vector<Refused> refused;
    try {
        each_file(
            *snap, s.root(), lang, scope, [&](const std::string& path, const std::string& text) {
                if (!pattern.may_match(text)) {
                    return; // no parse for a file without the pattern's literals
                }
                auto planned = edit::structural_rewrite(pattern, replacement, text, {});
                if (planned.empty()) {
                    return;
                }
                std::string after = edit::apply_edits(text, planned);
                if (edit::syntax_error_count(lang, after) > edit::syntax_error_count(lang, text)) {
                    refused.push_back({path, "the rewrite adds parse errors; left unchanged"});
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
                    files.push_back(
                        {s.root() / core::path_from_utf8(path), text, std::move(after)});
                }
            });
    } catch (const indexer::PatternError& e) {
        throw UsageError(e.problem(), e.fix());
    }

    Answer a;
    a.exit = refused.empty() ? Exit::ok : Exit::verdict_false;
    const auto outcome =
        dry_run ? edit::ReplaceOutcome{} : edit::replace_files(files, fault, s.root());
    for (const auto& b : outcome.blocked) {
        refused.push_back({plan[b.file].path, b.problem + "; fix: " + b.fix});
        if (!b.drifted) {
            a.exit = Exit::internal;
        } else if (a.exit == Exit::ok) {
            a.exit = Exit::verdict_false;
        }
    }
    std::vector<std::size_t> done; // of `plan`
    if (outcome.failed) {
        std::ranges::transform(outcome.left, std::back_inserter(done),
                               &edit::ReplaceOutcome::Problem::file);
    } else if (outcome.blocked.empty()) {
        done.resize(plan.size());
        std::iota(done.begin(), done.end(), std::size_t{0});
    }

    auto& d = s.doc();
    const auto changed = d.array();
    std::size_t replaced = 0;
    std::string diff;
    for (const std::size_t i : done) {
        d.push(changed, d.string(plan[i].path));
        replaced += plan[i].replacements;
        diff += dry_run
                    ? plan[i].diff
                    : edit::unified_diff(plan[i].path, files[i].before, std::move(plan[i].edits));
    }
    d.set(s.data(), "files", changed);
    d.set(s.data(), "replaced", d.integer(static_cast<std::int64_t>(replaced)));
    const auto refused_list = d.array();
    std::string refused_text;
    for (const auto& r : refused) {
        refused_text += "refused: " + r.path + " (" + r.reason + ")\n";
        const auto item = d.object();
        d.set(item, "path", d.string(r.path));
        d.set(item, "reason", d.string(r.reason));
        d.push(refused_list, item);
    }
    d.set(s.data(), "refused", refused_list);
    d.set(s.data(), "dry_run", d.boolean(dry_run));

    a.summary = std::to_string(replaced) + " replacements in " + std::to_string(done.size()) +
                " files" + (dry_run ? " (dry run: nothing written)" : " (written)");
    std::string split;
    if (!outcome.blocked.empty()) {
        a.summary = "nothing was written: " + outcome.blocked.front().problem +
                    " (fix: " + outcome.blocked.front().fix + ")";
        const auto not_written = d.array();
        for (const auto& each : plan) {
            d.push(not_written, d.string(each.path));
        }
        d.set(s.data(), "not_written", not_written);
    } else if (outcome.failed) {
        a.exit = Exit::internal;
        a.summary = "stopped half way, and " + std::to_string(done.size()) + " of " +
                    core::counted(plan.size(), "file") +
                    " could not be put back: " + outcome.failed->problem +
                    " (fix: " + outcome.failed->fix + ")";
        const auto not_written = d.array(); // all without the new text: what is left to do
        const auto restored = d.array();    // those of them that were written, and put back
        for (std::size_t i = 0, next = 0; i < plan.size(); ++i) {
            if (next < done.size() && done[next] == i) {
                split += "written: " + plan[i].path + " (" + outcome.left[next++].problem + ")\n";
            } else if (i < outcome.failed->file) {
                split += "written, and put back: " + plan[i].path + "\n";
                d.push(restored, d.string(plan[i].path));
                d.push(not_written, d.string(plan[i].path));
            } else {
                split += "not written: " + plan[i].path + "\n";
                d.push(not_written, d.string(plan[i].path));
            }
        }
        d.set(s.data(), "not_written", not_written);
        d.set(s.data(), "restored", restored);
    }
    a.text = diff + refused_text + split + a.summary + "\n";
    if (dry_run && replaced != 0) {
        std::string write = "ulsp sg --root " + core::shell_word(s.root().string()) + " --lang " +
                            core::shell_word(params.lang) +
                            " --rewrite=" + core::shell_word(replacement) + " -- " +
                            core::shell_word(params.pattern);
        for (const auto& path : scope.paths()) { // absolute: it may be run from anywhere
            write += " " + core::shell_word((s.root() / core::path_from_utf8(path)).string());
        }
        a.next.push_back(std::move(write));
    }
    if (!dry_run && replaced != 0) {
        a.next.push_back("ulsp sync " + core::shell_word(s.root().string()));
    }
    return a;
}

} // namespace

Answer sg_rewrite(Session& s, const mcp::StructuralParams& params, const std::string& replacement,
                  const edit::ReplaceFault& fault) {
    const auto& lang = language(s, params.lang);
    const auto pattern = compile(lang, params.pattern);
    const auto back = s.args().has("--dry-run") ? PutBack{} : put_back_stopped(s);
    back.set(s.doc(), s.data());
    try {
        return rewrite(s, params, replacement, fault, lang, *pattern);
    } catch (const core::Error& e) {
        if (back.paths.empty()) {
            throw;
        }
        throw back.after(e);
    }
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
    std::vector<indexer::PathScope> scopes;
    scopes.reserve(rules.size());
    for (const auto& rule : rules) {
        scopes.push_back(scope_of(s, *snap, rule.paths, "[rule." + rule.id + "]: "));
    }
    auto& d = s.doc();
    const auto list = d.array();
    std::string text;
    std::size_t matches = 0;
    for (std::size_t i = 0; i < compiled.size(); ++i) {
        const Rule* rule = compiled[i].first;
        const indexer::StructuralPattern& pattern = *compiled[i].second;
        each_file(*snap, s.root(), language(s, rule->lang), scopes[i],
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
                                  core::visible(src.line(line)) + "\n";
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
