// `ulsp report`: one Markdown file to attach to an issue, and the address of the
// issue form with its fields filled in (docs/engine/crash-reports.md). Nothing is
// sent from here.
#include "cli/verbs.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/marker.hpp"
#include "engine/crash/files.hpp"
#include "engine/index/index_stats.hpp"
#include "engine/render/text_frame.hpp"
#include "report/report.hpp"

#include <chrono>
#include <cstdlib>
#include <format>
#include <fstream>
#include <optional>
#include <random>
#include <system_error>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;

/// The crash files a report holds; older ones stay on disk.
constexpr std::size_t crashes_reported = 3;

std::string first_set(std::initializer_list<const char*> variables) {
    for (const char* name : variables) {
        if (const char* value = std::getenv(name); value != nullptr && *value != '\0') {
            return value;
        }
    }
    return {};
}

report::Redactor redactor() {
    const std::string home = first_set({"HOME", "USERPROFILE"});
    std::string user = first_set({"USER", "LOGNAME", "USERNAME"});
    if (user.empty()) {
        user = fs::path(home).filename().string();
    }
    return {home, user};
}

/// `--out`, or a new name in the current directory.
fs::path destination(const Session& s) {
    const auto now = std::chrono::floor<std::chrono::seconds>(s.env().clock.wall_now());
    const fs::path named =
        s.args().value("--out").value_or(std::format("ulsp-report-{:%Y%m%d-%H%M%S}.md", now));
    const fs::path file = named.is_relative() ? s.env().cwd / named : named;
    std::error_code ec;
    if (fs::exists(fs::symlink_status(file, ec))) {
        throw UsageError("'" + file.string() + "' exists", "pass --out with a new file name");
    }
    return file;
}

/// The report file, written as it is put together: the index comes last, because
/// reading a damaged one may be what crashes, and then the rest is on disk.
class Writer {
public:
    explicit Writer(const fs::path& file) : file_(file), out_(file, std::ios::binary) {}

    void section(std::string_view title, std::string_view text) {
        out_ << "\n## " << title << "\n\n" << text;
        check();
    }

    void heading(std::string_view text) {
        out_ << text;
        check();
    }

private:
    void check() {
        out_.flush();
        if (!out_) {
            throw core::IoError("ulsp report", "cannot write " + file_.string(),
                                "pass --out with a file in a writable directory");
        }
    }

    const fs::path& file_;
    std::ofstream out_;
};

std::string index_text(Session& s, const report::Redactor* names) {
    try {
        const auto snap = s.open_for_query().snapshot();
        const auto stats =
            indexer::index_stats(*snap, analysis::parse::LanguageRegistry::builtin());
        return report::index_section(stats, render::freshness(snap->status()), names);
    } catch (const VerbFailure& e) {
        // "No index", "unusable": the reason can hold a path.
        return "- index: " + (names != nullptr ? (*names)(e.problem()) : "none usable") + "\n";
    } catch (const std::exception& e) {
        const auto at = core::where_made(e);
        return "- index: cannot be read (" + std::string(core::source_file(at)) + ":" +
               std::to_string(at.line()) + ").\n";
    }
}

std::string logs_text(const Session& s, const report::Redactor* names) {
    std::string out;
    const fs::path base = cache::cache_base(s.env().cache);
    for (const auto& [title, file] :
         {std::pair{"daemon.log", base / "daemon.log"},
          std::pair{"this workspace's ulsp.log", s.cache_dir() / cache::log_file}}) {
        if (const auto lines = report::log_section(file, names); !lines.empty()) {
            out +=
                std::string(out.empty() ? "" : "\n") + title + ":\n\n```text\n" + lines + "```\n";
        }
    }
    return out.empty() ? "None.\n" : out;
}

} // namespace

Answer verb_report(Session& s) {
    const fs::path file = destination(s);
    const report::Redactor redact = redactor();
    const report::Redactor* const names = s.args().has("--include-paths") ? &redact : nullptr;
    std::random_device random;
    const std::uint64_t salt = (std::uint64_t{random()} << 32U) | random();

    auto crashes = crash::read_crash_files(crash::crash_dir(cache::cache_base(s.env().cache)));
    crashes.resize(std::min(crashes.size(), crashes_reported));

    Writer out(file);
    out.heading("# ulsp report\n\nMade by `ulsp report`" +
                std::string(names != nullptr ? " --include-paths" : "") +
                ". What is in it: docs/engine/crash-reports.md.\n");
    out.heading(report::what_happened());
    out.section("Build", report::build_section());
    out.section("Crashes", report::crash_section(crashes));
    const auto ask = [&](std::string_view command) {
        return s.env().ask_daemon ? s.env().ask_daemon(command)
                                  : std::string("daemon: not asked\n");
    };
    const std::string status = ask("status");
    out.section("Daemon", report::daemon_section(status, salt));
    if (!status.starts_with("daemon: ")) { // it answers: ask about the process too
        out.section("Daemon process", report::daemon_section(ask("stats"), salt));
    }
    out.section("Settings", report::settings_section(s.root()));
    out.section("Logs", logs_text(s, names));
    out.section("Workspace",
                "- workspace: " +
                    (names != nullptr ? redact(s.root().string())
                                      : report::hashed(s.root().string(), salt)) +
                    "\n- marker: " +
                    (cache::usable(cache::read_marker(s.root())) ? "complete" : "not usable") +
                    "\n" + index_text(s, names));

    const crash::CrashFile* const newest = crashes.empty() ? nullptr : &crashes.front();
    const std::string url = report::issue_url(newest);
    const std::string gh = report::gh_command(file, newest);
    auto& d = s.doc();
    d.set(s.data(), "report", d.string(file.string()));
    d.set(s.data(), "url", d.string(url));
    d.set(s.data(), "gh", d.string(gh));
    d.set(s.data(), "crashes", d.integer(static_cast<std::int64_t>(crashes.size())));
    d.set(s.data(), "include_paths", d.boolean(names != nullptr));
    Answer a;
    a.summary =
        "report with " + std::to_string(crashes.size()) + " crashes written to " + file.string();
    a.text =
        "Wrote " + file.string() + "\n\n" + "It holds: the build and system, " +
        std::to_string(crashes.size()) +
        " crash file(s), the daemon's counters, the names of settings in use,\n"
        "the time, level and place of recent log lines, this workspace's counts per language.\n" +
        (names != nullptr
             ? "With --include-paths: the workspace path and log messages too, which can name "
               "files "
               "and symbols.\nYour home directory and user name are taken out. Read it before you "
               "post it.\n"
             : "It leaves out: source, queries, the names of files and symbols, your home "
               "directory "
               "and user name.\n") +
        "\nNothing was sent. Say what happened at the top of the file, then file it, either\n"
        "in a browser: open this address and attach the file,\n\n" +
        url + "\n\nor with GitHub's CLI, the file becoming the issue's text:\n\n" + gh + "\n";
    return a;
}

} // namespace ulsp::cli
