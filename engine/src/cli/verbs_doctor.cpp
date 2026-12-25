// `ulsp doctor`: what a person or an agent needs when something is wrong. One row per
// thing that can drift, each with the command that puts it right. A warning is worth
// knowing and changes nothing; a failure is exit 1. A repository nobody indexed yet
// is healthy: the first question an agent asks builds its index (ADR 0015).
#include "cli/verbs.hpp"
#include "engine/cache/marker.hpp"
#include "engine/cache/workspace_root.hpp"
#include "engine/core/environment.hpp"
#include "engine/core/shell_word.hpp"
#include "engine/core/units.hpp"
#include "engine/crash/files.hpp"
#include "engine/render/left_out.hpp"
#include "engine/session/serve_settings.hpp"
#include "engine/version.h"
#include "engine/workspace/config.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <system_error>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;

struct Row {
    enum class Status : std::uint8_t { ok, warn, fail };

    std::string check;
    Status status = Status::ok;
    std::string detail;
    /// A command to run, or what to change; "" on a row that needs nothing.
    std::string fix;
};

using Status = Row::Status;

std::string_view to_string(Status status) {
    return status == Status::ok ? "ok" : status == Status::warn ? "warn" : "fail";
}

std::string init_command(const Session& s) {
    return "ulsp init " + core::shell_word(s.root().string());
}

/// The running daemon against this binary: clients of another version make it hand over.
Row daemon_row(const Session& s) {
    Row row{"daemon", Status::ok, {}, {}};
    if (!s.env().outside.ask_daemon) {
        row.detail = "not asked";
        return row;
    }
    const std::string answer = s.env().outside.ask_daemon("status");
    if (answer.starts_with("daemon: not running")) {
        row.detail = "not running; a client starts it on demand";
        return row;
    }
    if (answer.starts_with("daemon: ")) {
        return {"daemon", Status::fail,
                "it does not answer: " + answer.substr(8, answer.find('\n') - 8),
                "ulsp daemon stop"};
    }
    constexpr std::string_view key = "\nversion: ";
    const auto at = answer.find(key);
    const std::string version =
        at == std::string::npos
            ? "of unknown version"
            : answer.substr(at + key.size(), answer.find('\n', at + 1) - at - key.size());
    row.detail = "running, ulsp " + version;
    if (version != version_string()) {
        row.status = Status::warn;
        row.detail += "; this is " + std::string(version_string());
        row.fix = "ulsp daemon stop";
    }
    return row;
}

/// Whether this ulsp keeps itself up to date.
void update_row(const Session& s, std::vector<Row>& rows) {
    if (!s.env().outside.updates) {
        return;
    }
    try {
        const UpdateStanding standing = s.env().outside.updates();
        rows.push_back(
            {"updates", standing.wrong ? Status::warn : Status::ok, standing.line, standing.fix});
    } catch (const core::Error& e) {
        rows.push_back({"updates", Status::warn, e.problem(), e.fix()});
    }
}

/// What an edit of `file` that was killed left there: the command that wrote it puts
/// it back, or clears it away.
void leftover(Row& row, const fs::path& left, bool gone, const std::string& fix) {
    if (left.empty()) {
        return;
    }
    row.status = gone ? Status::fail : std::max(row.status, Status::warn);
    row.detail += gone ? " is gone: an interrupted edit left it at " + left.string()
                       : "; an interrupted edit left an earlier configuration at " + left.string();
    row.fix = row.fix.empty() ? fix : row.fix;
}

/// A row for each client that is set up, and one for the others.
void client_rows(const Session& s, std::vector<Row>& rows) {
    if (!s.env().outside.clients) {
        return;
    }
    using State = ClientSetup::State;
    std::string absent;
    for (const ClientSetup& c : s.env().outside.clients()) {
        Row row{"client " + c.client, Status::ok, c.file.string(), {}};
        switch (c.state) {
        case State::absent:
            if (c.leftover.empty()) {
                absent += (absent.empty() ? "" : ", ") + c.client;
                continue;
            }
            row.detail += " has no ulsp entry";
            break;
        case State::interrupted:
            break;
        case State::current:
            row.detail += " starts ulsp";
            break;
        case State::by_hand:
            row.detail += " has a ulsp entry `ulsp install` did not write";
            break;
        case State::outdated:
            row.status = Status::warn;
            row.detail += " has an entry an earlier version wrote";
            row.fix = "ulsp install --client " + c.client;
            break;
        case State::unreadable:
            row.status = Status::fail;
            row.detail += ": " + c.problem;
            row.fix = "repair the file, then ulsp install --client " + c.client;
            break;
        }
        leftover(row, c.leftover, c.state == State::interrupted,
                 "ulsp install --client " + c.client);
        rows.push_back(std::move(row));
    }
    if (!absent.empty()) {
        rows.push_back({"clients",
                        Status::ok,
                        "not set up: " + absent + " (`ulsp install --client <name>`)",
                        {}});
    }
}

/// The `.mcp.json` a repository shares, when it has one: who the entry in it works for.
void project_row(const Session& s, std::vector<Row>& rows) {
    if (!s.env().outside.project) {
        return;
    }
    using State = ProjectEntry::State;
    const ProjectEntry found = s.env().outside.project(s.root());
    const std::string fix = "ulsp install --project --root=" + core::shell_word(s.root().string());
    Row row{".mcp.json", Status::ok, found.file.string(), {}};
    const auto worth_changing = [&](const char* detail) {
        row.status = Status::warn;
        row.detail += detail;
        row.fix = fix;
    };
    switch (found.state) {
    case State::no_file:
        return;
    case State::absent:
        row.detail +=
            " has no ulsp entry (`ulsp install --project` adds one for all who work here)";
        break;
    case State::shared:
        row.detail += " starts ulsp, and fetches it for who has none";
        break;
    case State::own:
        row.detail += " has a ulsp entry of its own";
        break;
    case State::needs_ulsp:
        worth_changing(" starts an installed ulsp: it fails for everyone who has none, with no "
                       "word on how to get it");
        break;
    case State::fetches:
        worth_changing(" asks the network for ulsp at each start, also where it is installed");
        break;
    case State::reworded:
        worth_changing(" has an earlier version's ulsp entry");
        break;
    case State::unreadable:
        row.status = Status::warn;
        row.detail += ": " + found.problem;
        row.fix = "repair the file, then " + fix;
        break;
    case State::interrupted:
        break;
    }
    leftover(row, found.leftover, found.state == State::interrupted, fix);
    rows.push_back(std::move(row));
}

std::uint64_t dir_bytes(const fs::path& dir) {
    std::uint64_t total = 0;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->is_regular_file(ec)) {
            total += it->file_size(ec);
        }
    }
    return total;
}

Row cache_row(const Session& s) {
    const fs::path base = cache::cache_base(s.env().cache);
    std::error_code ec;
    try {
        for (const fs::path& dir : {base, s.cache_dir()}) {
            if (fs::exists(fs::symlink_status(dir, ec))) {
                cache::ensure_private_dir(dir);
            }
        }
    } catch (const core::Error& e) {
        return {"cache", Status::fail, e.problem(), e.fix()};
    }
    const bool own = fs::exists(s.cache_dir(), ec);
    std::string others;
    for (const fs::path& other : cache::caches_of_other_versions(s.cache_dir())) {
        others += "; another ulsp version's " + other.filename().string() + " " +
                  core::size_text(dir_bytes(other));
    }
    return {"cache",
            Status::ok,
            s.cache_dir().string() + " (" +
                (own ? core::size_text(dir_bytes(s.cache_dir())) : std::string("none yet")) + ")" +
                others + "; every cache: " + core::size_text(dir_bytes(base)),
            {}};
}

/// Everything that is wrong with the ULSP_* variables, not the first alone. `ulsp serve`
/// does not start with one that fails here.
Row environment_row() {
    Row row{"environment", Status::ok, {}, {}};
    const auto add = [&](Status status, const std::string& detail, const std::string& fix) {
        row.status = std::max(row.status, status);
        row.detail += (row.detail.empty() ? "" : "; ") + detail;
        row.fix += (row.fix.empty() ? "" : "; ") + fix;
    };
    for (const auto& variable : core::environment_variables()) {
        try {
            static_cast<void>(session::serve_settings([&](const char* name) -> const char* {
                return variable.name == name ? std::getenv(name) : nullptr;
            }));
        } catch (const core::Error& e) {
            add(Status::fail, e.problem(), e.fix());
        }
    }
    for (const auto& ignored : core::ignored_variables()) {
        add(ignored.renamed ? Status::fail : Status::warn, ignored.name + " is not read",
            ignored.fix);
    }
    if (row.status == Status::ok) {
        row.detail = "every ULSP_* variable set is one ulsp takes";
    }
    return row;
}

Row config_row(const Session& s) {
    std::error_code ec;
    std::string file = "no ulsp.toml: the defaults";
    for (const char* name : {"ulsp.toml", ".ulsp/config.toml"}) {
        if (fs::exists(s.root() / name, ec)) {
            file = name + std::string(" is valid");
        }
    }
    try {
        static_cast<void>(workspace::Config::load(s.root(), ""));
        return {"config", Status::ok, file, {}};
    } catch (const core::Error& e) {
        return {"config", Status::fail, e.problem(), e.fix()};
    }
}

/// Source the index leaves out by ulsp's own judgement: what a "0 callers" is silent about.
void left_out_rows(Session& s, std::vector<Row>& rows) {
    const auto& status = s.open_for_status().snapshot()->status();
    const auto& report = *status.left_out; // set by the walk that call made
    if (!report.git_problem.empty()) {
        rows.push_back(
            {"git index", Status::warn,
             "not read, so directories are judged by their names alone: " + report.git_problem,
             "check it with `git status`"});
    }
    if (report.source() == 0) {
        rows.push_back({"left out", Status::ok, "no source file that git tracks", {}});
        return;
    }
    const auto& first = report.rows.front();
    rows.push_back({"left out", Status::warn, render::left_out_note(status),
                    "under [index] in ulsp.toml, " + workspace::toml_line(first) + " indexes " +
                        first.path + "; without the \"!\" it stays out and this row goes"});
}

struct Index {
    std::map<std::string, std::uint64_t> extractors;
    std::size_t directories = 0;
};

/// The checkpoint this repository's questions are answered from; nothing yet is no failure.
Index index_rows(Session& s, std::vector<Row>& rows) {
    Index out;
    std::error_code ec;
    if (const auto refused = cache::no_project_in(s.root(), s.env().cache)) {
        rows.push_back(
            {"index", Status::ok, "none: " + refused->problem + "; " + refused->fix, {}});
        return out;
    }
    if (!fs::exists(s.cache_dir() / cache::index_file, ec)) {
        rows.push_back({"index",
                        Status::ok,
                        "none yet: an agent's first call builds it, and `" + init_command(s) +
                            "` does for the command line",
                        {}});
        return out;
    }
    try {
        const auto loaded = cache::load_checkpoint(s.cache_dir(), {});
        const auto& state = loaded.state;
        for (const auto& [id, version] : state.languages) {
            out.extractors[id] = version;
        }
        std::set<std::string> directories;
        for (const auto& record : state.records) {
            directories.insert(record->path.substr(0, record->path.rfind('/') + 1));
        }
        out.directories = directories.size();
        rows.push_back({"index",
                        Status::ok,
                        "epoch " + std::to_string(state.meta.epoch) + ", " +
                            std::to_string(state.records.size()) + " files, written by ulsp " +
                            state.meta.engine_version,
                        {}});
    } catch (const core::Error& e) {
        rows.push_back({"index", Status::fail, e.problem(), init_command(s)});
        return out;
    }
    try {
        left_out_rows(s, rows);
    } catch (const core::Error& e) {
        rows.push_back({"left out", Status::fail, e.problem(), e.fix()});
    }
    const auto marker = cache::read_marker(s.root());
    if (!marker.marker) {
        rows.push_back({"marker",
                        Status::ok,
                        "none: `ulsp init` and `ulsp sync` write it, for `ulsp status --strict`",
                        {}});
    } else if (!marker.marker->complete) {
        rows.push_back({"marker", Status::warn, "the last sync did not finish",
                        "ulsp sync " + core::shell_word(s.root().string())});
    } else {
        rows.push_back({"marker",
                        Status::ok,
                        cache::marker_path(s.root()).string() +
                            cache::other_writer(*marker.marker, s.cache_dir()),
                        {}});
    }
    return out;
}

/// `directories`: what the index knows of; the watch needs one each, at least.
Row watch_row([[maybe_unused]] std::size_t directories) {
#if defined(__linux__)
    std::ifstream in("/proc/sys/fs/inotify/max_user_watches");
    std::uint64_t limit = 0;
    if (!(in >> limit)) {
        return {"watch limit", Status::warn, "cannot read /proc/sys/fs/inotify/max_user_watches",
                "mount /proc"};
    }
    const std::string detail = "fs.inotify.max_user_watches is " + std::to_string(limit);
    const std::string raise = "sudo sysctl fs.inotify.max_user_watches=524288";
    if (limit < directories) {
        return {"watch limit", Status::fail,
                detail + ", under this repository's " + std::to_string(directories) +
                    " directories: changes show after up to 30 s",
                raise};
    }
    constexpr std::uint64_t shared_comfortably = 16'384; // editors and other watchers use them too
    return {"watch limit", limit < shared_comfortably ? Status::warn : Status::ok, detail,
            limit < shared_comfortably ? raise : ""};
#else
    return {"watch limit", Status::ok, "none on this platform", {}};
#endif
}

/// One row for them all: a grammar the parser cannot load, and the languages the next
/// sync reads again because their rules changed.
Row grammar_row(Session& s, const Index& index) {
    std::shared_ptr<const analysis::parse::LanguageRegistry> languages;
    try {
        languages = s.languages();
    } catch (const core::Error& e) { // what `ulsp serve` would meet
        return {"plugins", Status::fail, e.problem(), e.fix()};
    }
    std::string refused;
    std::size_t changed = 0;
    for (const auto& language : languages->languages()) {
        const auto abi = ts_language_abi_version(language->ts_language());
        if (abi < TREE_SITTER_MIN_COMPATIBLE_LANGUAGE_VERSION ||
            abi > TREE_SITTER_LANGUAGE_VERSION) {
            refused += (refused.empty() ? "" : ", ") + std::string(language->id()) + " (ABI " +
                       std::to_string(abi) + ")";
        }
        const auto it = index.extractors.find(std::string(language->id()));
        changed += it != index.extractors.end() && it->second != language->extractor_version();
    }
    const std::string count = std::to_string(languages->languages().size());
    if (!refused.empty()) {
        return {"grammars", Status::fail, "the parser cannot load " + refused, "ulsp update"};
    }
    return {"grammars",
            Status::ok,
            "all " + count + " load" +
                (changed == 0 ? ""
                              : "; the rules of " + std::to_string(changed) +
                                    " changed since the index, the next sync reads their files "
                                    "again"),
            {}};
}

void crash_row(const Session& s, std::vector<Row>& rows) {
    const fs::path dir = crash::crash_dir(cache::cache_base(s.env().cache));
    if (const auto crashes = crash::read_crash_files(dir); !crashes.empty()) {
        rows.push_back({"crashes", Status::warn,
                        std::to_string(crashes.size()) + " crash files in " + dir.string(),
                        "ulsp report"});
    }
}

} // namespace

Answer verb_doctor(Session& s) {
    std::vector<Row> rows;
    rows.push_back({"engine", Status::ok, "ulsp " + std::string(version_string()), {}});
    update_row(s, rows);
    rows.push_back(daemon_row(s));
    client_rows(s, rows);
    project_row(s, rows);
    rows.push_back(cache_row(s));
    rows.push_back(environment_row());
    rows.push_back(config_row(s));
    const Index index = index_rows(s, rows);
    rows.push_back(watch_row(index.directories));
    rows.push_back(grammar_row(s, index));
    crash_row(s, rows);

    Answer a;
    std::array<std::size_t, 3> counts{};
    auto& d = s.doc();
    const auto list = d.array();
    for (const Row& row : rows) {
        ++counts.at(static_cast<std::size_t>(row.status));
        const std::string word =
            row.status == Status::fail ? "FAIL" : std::string(to_string(row.status));
        a.text += word + std::string(6 - word.size(), ' ') + row.check + ": " + row.detail + "\n";
        if (!row.fix.empty()) {
            a.text += "      fix: " + row.fix + "\n";
        }
        if (row.fix.starts_with("ulsp ")) {
            a.next.push_back(row.fix);
        }
        const auto item = d.object();
        d.set(item, "check", d.string(row.check));
        d.set(item, "status", d.string(to_string(row.status)));
        d.set(item, "detail", d.string(row.detail));
        d.set(item, "fix", d.string(row.fix));
        d.push(list, item);
    }
    d.set(s.data(), "checks", list);
    const auto [ok, warnings, failed] = counts;
    d.set(s.data(), "warnings", d.integer(static_cast<std::int64_t>(warnings)));
    d.set(s.data(), "failed", d.integer(static_cast<std::int64_t>(failed)));
    a.summary = std::to_string(ok) + " ok, " + std::to_string(warnings) +
                (warnings == 1 ? " warning, " : " warnings, ") + std::to_string(failed) + " failed";
    a.text += a.summary + "\n";
    a.exit = failed == 0 ? Exit::ok : Exit::verdict_false;
    return a;
}

} // namespace ulsp::cli
