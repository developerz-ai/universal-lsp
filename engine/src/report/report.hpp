// What `ulsp report` says, made from what is lying around (docs/engine/crash-reports.md).
//
// Nothing of the user's is in it unless `names` asks: no source, query, file or
// symbol name. That holds by construction, not by filtering: each function below
// builds its text from values it recognises — a number, a word of ours, a place in
// this codebase — and drops the rest. `names` adds text that can name files; the
// home directory and the user name go even then (`Redactor`).
#ifndef ULSP_ENGINE_SRC_REPORT_REPORT_HPP
#define ULSP_ENGINE_SRC_REPORT_REPORT_HPP

#include "engine/core/clock.hpp"
#include "engine/crash/files.hpp"
#include "engine/index/index_stats.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::report {

/// Takes the home directory and the user name out of text. A Windows home
/// ("C:\\Users\\Ann") matches in any case and with either separator, as Windows
/// resolves it; a POSIX one exactly.
class Redactor {
public:
    Redactor(std::string home, std::string user) : home_(std::move(home)), user_(std::move(user)) {}

    std::string operator()(std::string text) const;

private:
    std::string home_; // becomes "~"
    std::string user_; // as a word of its own becomes "<user>"
};

/// A workspace root as 12 hex digits: the same within one report, and useless
/// outside it — `salt` is random per report, so nobody can check a guessed path.
std::string hashed(std::string_view root, std::uint64_t salt);

/// `- name: value` lines: version, commit, build, platform, system, CPUs.
std::string build_section();

/// Each file's own lines, as code blocks.
std::string crash_section(const std::vector<crash::CrashFile>& files);

/// `ulsp daemon status` and `stats`, reduced to counters, states and hashed roots.
std::string daemon_section(std::string_view text, std::uint64_t salt);

/// The names of the settings in force: ulsp.toml keys, environment variables.
std::string settings_section(const std::filesystem::path& root);

/// The end of a log file: time, level and place in this codebase per line, equal
/// neighbours counted; with `names`, the messages too. "" when there is no log.
std::string log_section(const std::filesystem::path& file, const Redactor* names);

/// A snapshot's counts per language and the format numbers; with `names`, the
/// files whose extraction failed.
std::string index_section(const indexer::IndexStats& stats, std::string_view freshness,
                          const Redactor* names);

/// The new-issue page with bug.yml's fields filled in from the newest crash (or,
/// without one, the build): at most `max_issue_url` long, each field cut to
/// `max_url_field` bytes before it is encoded.
inline constexpr std::size_t max_issue_url = 6000; // GitHub refuses one past 8 KiB
inline constexpr std::size_t max_url_field = 200;
std::string issue_url(const crash::CrashFile* crash);

/// The `gh` command that files the report at `file` as an issue's body: for whoever
/// has a terminal and no browser, an agent included.
enum class Shell : std::uint8_t { posix, powershell };
#if defined(_WIN32)
inline constexpr Shell this_shell = Shell::powershell;
#else
inline constexpr Shell this_shell = Shell::posix;
#endif
std::string gh_command(const std::filesystem::path& file, const crash::CrashFile* crash,
                       Shell shell = this_shell);

/// The report's first section: where its author says what happened, which the body
/// `gh_command` posts would otherwise lack.
std::string what_happened();

/// "Linux 6.8.0 x86_64".
std::string system_name();

} // namespace ulsp::report

#endif // ULSP_ENGINE_SRC_REPORT_REPORT_HPP
