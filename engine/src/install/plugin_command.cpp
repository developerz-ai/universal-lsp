#include "engine/install/plugin_command.hpp"

#include "analysis/grammars.hpp"
#include "analysis/parse/plugin_languages.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/workspace_root.hpp"
#include "engine/install/plugin_tree.hpp"
#include "engine/plugin/registry.hpp"
#include "engine/update/http.hpp"
#include "engine/version.h"

#include <cstdint>
#include <system_error>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

cli::Answer passed(const plugin::CheckReport& report, cli::Output& out) {
    auto& doc = out.doc;
    const auto languages = doc.array();
    const auto queries = doc.array();
    const auto provisional = doc.array();
    cli::Answer answer;
    answer.summary = "ok: " + report.name + " " + report.version;
    answer.text = answer.summary + (report.description.empty() ? "" : ", " + report.description) +
                  "\n  languages:";
    for (const std::string& language : report.languages) {
        answer.text += " " + language;
        doc.push(languages, doc.string(language));
    }
    answer.text += "\n  queries:";
    for (const std::string_view query : report.queries) {
        answer.text += " " + std::string(query);
        doc.push(queries, doc.string(query));
    }
    answer.text += "\n  callbacks: " + std::to_string(report.callbacks) + "\n";
    if (!report.provisional.empty()) {
        answer.text += "  provisional:";
        for (const std::string_view key : report.provisional) {
            answer.text += (key == report.provisional.front() ? " " : ", ") + std::string(key);
            doc.push(provisional, doc.string(key));
        }
        answer.text += "\n  note: a minor release of ulsp may change what is provisional; check "
                       "the plugin again after each (docs/plugins/schema.md)\n";
    }
    doc.set(out.data, "name", doc.string(report.name));
    doc.set(out.data, "version", doc.string(report.version));
    doc.set(out.data, "description", doc.string(report.description));
    doc.set(out.data, "languages", languages);
    doc.set(out.data, "queries", queries);
    doc.set(out.data, "callbacks", doc.integer(static_cast<std::int64_t>(report.callbacks)));
    doc.set(out.data, "provisional", provisional);
    return answer;
}

/// An invalid plugin is an answer, exit 1, and no failure of ulsp: only the disk is.
cli::Answer check(const fs::path& dir, const plugin::LoadOptions& options, cli::Output& out) {
    try {
        const plugin::CheckReport report = plugin::check_plugin_dir(dir, options);
        analysis::parse::check_queries(plugin::load_plugin_dir(dir, options));
        return passed(report, out);
    } catch (const core::Error& e) {
        // Its table, a budget it overran, a query its grammar does not have.
        if (e.code() != core::ErrorCode::plugin && e.code() != core::ErrorCode::budget_exceeded &&
            e.code() != core::ErrorCode::config) {
            throw;
        }
        cli::Answer answer;
        answer.exit = cli::Exit::verdict_false;
        answer.summary = "invalid: " + e.seam() + ": " + e.problem() + " (fix: " + e.fix() + ")";
        return answer;
    }
}

/// `data.plugins`: what ulsp.lock pins now, whatever the command did.
std::size_t set_pins(const PluginEnv& env, cli::Output& out) {
    auto& doc = out.doc;
    const auto list = doc.array();
    const auto pins = pinned_plugins(env);
    for (const PinnedPlugin& pin : pins) {
        const auto item = doc.object();
        doc.set(item, "name", doc.string(pin.pin.name));
        doc.set(item, "git", doc.string(pin.pin.git));
        doc.set(item, "ref", doc.string(pin.pin.ref));
        doc.set(item, "commit", doc.string(pin.pin.commit));
        doc.set(item, "content", doc.string(pin.pin.content));
        doc.set(item, "state", doc.string(pin.state));
        doc.push(list, item);
    }
    doc.set(out.data, "lockfile", doc.path(env.root / "ulsp.lock"));
    doc.set(out.data, "plugins", list);
    return pins.size();
}

} // namespace

cli::Answer run_plugin(const cli::Parsed& parsed, const PluginEnv& env, cli::Output& out) {
    const std::string_view verb = parsed.command->sub;
    const std::string argument =
        parsed.positional.empty() ? std::string() : parsed.positional.front();
    if (verb == "check") {
        std::error_code ec;
        if (!fs::is_directory(argument, ec)) {
            throw cli::UsageError("the plugin '" + argument + "' is not a directory",
                                  "give the one holding plugin.lua", parsed.command);
        }
        return check(argument, env.options, out);
    }
    cli::Answer answer;
    try {
        if (verb == "install") {
            answer.text = argument.empty() ? restore_plugins(env)
                                           : install_plugin(env, parse_plugin_source(argument));
        } else if (verb == "update") {
            answer.text = update_plugins(env, argument);
        } else if (verb == "remove") {
            answer.text = remove_plugin(env, argument);
        } else if (verb == "list") {
            answer.text = list_plugins(env);
        } else {
            throw core::InvariantError(
                "install::run_plugin", "no `plugin " + std::string(verb) + "` here",
                "the command table (engine/src/cli/commands_setup.cpp) lists one "
                "more plugin command than this function runs");
        }
        answer.summary = "ulsp.lock pins " + std::to_string(set_pins(env, out)) + " plugins";
    } catch (const ProjectNotReady& e) { // as `ulsp sync` answers it
        throw cli::VerbFailure(cli::Exit::unusable, e.problem(), e.fix());
    }
    return answer;
}

Fetch http_fetch() {
    return [](const std::string& url) -> core::Result<std::string> {
        update::HttpOptions options;
        options.max_body = max_tree_bytes;
        options.headers.emplace_back("User-Agent", std::string("ulsp/") + ULSP_VERSION_STRING);
        core::Result<update::HttpResponse> response = update::http_get(url, options);
        if (!response) {
            return core::fail(core::IoError("install::http_fetch", response.error().problem(),
                                            response.error().fix()));
        }
        if (response.value().status != 200) {
            return core::fail(core::IoError(
                "install::http_fetch", "HTTP " + std::to_string(response.value().status),
                "check the repository URL and the ref; a private repository, or a forge that "
                "serves no archive at this path, is not supported "
                "(docs/plugins/distribution.md)"));
        }
        return std::move(response.value().body);
    };
}

cli::Answer run_plugin_command(const cli::Parsed& parsed, cli::Output& out) {
    PluginEnv env;
    std::error_code ec;
    if (const auto root = parsed.value("--root")) {
        env.root = *root;
    } else {
        // Where the index reads ulsp.lock from: one written below it would install nothing.
        const auto workspace = cache::workspace_root_of(fs::current_path(ec));
        env.root = workspace.root;
        if (const std::string note = workspace.note(); !note.empty()) {
            out.progress << "note: " << note << "\n";
        }
    }
    if (!fs::is_directory(env.root, ec)) {
        throw cli::UsageError("the project '" + env.root.generic_string() + "' is not a directory",
                              "pass an existing one as --root", parsed.command);
    }
    env.store = cache::plugin_store(cache::cache_env_from_environment());
    env.fetch = http_fetch();
    for (const analysis::Grammar& grammar : analysis::grammars()) {
        env.options.official_grammars.emplace_back(grammar.id);
    }
    try {
        return run_plugin(parsed, env, out);
    } catch (const fs::filesystem_error& e) {
        throw core::IoError("ulsp plugin", e.what(),
                            "check the permissions of the project root and the plugin store");
    }
}

} // namespace ulsp::install
