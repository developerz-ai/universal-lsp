#include "report/report.hpp"

#include "analysis/parse/language_registry.hpp"
#include "engine/cache/marker.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/core/error.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/shell_word.hpp"
#include "engine/crash/build.hpp"
#include "engine/rpc/json.hpp"
#include "engine/version.h"
#include "workspace/read_text.hpp"
#include "workspace/toml_lite.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <thread>
#include <utility>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/utsname.h>
#endif

namespace ulsp::report {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t log_lines = 60;
constexpr std::size_t log_tail_bytes = std::size_t{64} << 10;

/// A count, or a version.
bool number(std::string_view text) {
    return !text.empty() && text.size() <= 20 &&
           std::ranges::all_of(text, [](char c) { return (c >= '0' && c <= '9') || c == '.'; });
}

bool word_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
           c == '-' || static_cast<unsigned char>(c) >= 0x80;
}

/// The next line of `text`, which it is removed from.
std::string_view next_line(std::string_view& text) {
    const auto end = std::min(text.find('\n'), text.size());
    const auto line = text.substr(0, end);
    text.remove_prefix(std::min(end + 1, text.size()));
    return line;
}

std::string item(std::string_view key, std::string_view value) {
    return "- " + std::string(key) + ": " + std::string(value) + "\n";
}

/// What `daemon status` and `stats` say that is a number or one of `status_words`.
constexpr std::array<std::string_view, 31> status_keys{"version",
                                                       "uptime_s",
                                                       "mode",
                                                       "memory_budget",
                                                       "anon_rss",
                                                       "mapped_rss",
                                                       "workspaces",
                                                       "state",
                                                       "cache_role",
                                                       "files_done",
                                                       "files_pending",
                                                       "complete",
                                                       "memory_bytes",
                                                       "sessions",
                                                       "last_used_s",
                                                       "epoch",
                                                       "reloads",
                                                       "watch",
                                                       "symbols",
                                                       "edges",
                                                       "parse_errors",
                                                       "unparsed",
                                                       "failed",
                                                       "threads",
                                                       "context_switches",
                                                       "interactive_threads",
                                                       "workspaces_loaded",
                                                       "at_rest",
                                                       "idle_exit_ms",
                                                       "lsp_clients",
                                                       "mcp_clients"};
constexpr std::array<std::string_view, 12> status_words{"ok",      "true",   "false",  "daemon",
                                                        "runner",  "cold",   "none",   "warm",
                                                        "evicted", "writer", "reader", "indexing"};

/// One log line as the report shows it, without its time; "" for a line that is
/// not one of ours.
struct LogLine {
    std::string time;
    std::string text;
};

std::optional<LogLine> read_log_line(std::string_view line, const Redactor* names) {
    try {
        const auto doc = rpc::JsonDoc::parse(line);
        const std::string_view ts = doc.root().require("ts").as_string();
        const std::string_view level = doc.root().require("level").as_string();
        const auto at = doc.root().field("at"); // absent before 0.5
        const bool known =
            std::ranges::any_of(std::array{"trace", "debug", "info", "warn", "error"},
                                [&](std::string_view l) { return l == level; });
        if (!known || !std::ranges::all_of(ts, [](char c) {
                return (c >= '0' && c <= '9') || c == '-' || c == ':' || c == '.' || c == 'T' ||
                       c == 'Z';
            })) {
            return std::nullopt;
        }
        LogLine out{std::string(ts), std::string(level)};
        out.text += at.is_string() && core::is_source_place(at.as_string())
                        ? " " + std::string(at.as_string())
                        : " (place unknown)";
        if (names != nullptr) {
            out.text += " " + (*names)(std::string(doc.root().require("msg").as_string()));
        }
        return out;
    } catch (const core::ProtocolError&) {
        return std::nullopt; // the line the tail cut in half
    }
}

std::string percent_encoded(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if ((word_char(c) && static_cast<unsigned char>(c) < 0x80) || c == '.' || c == '~') {
            out += c;
        } else {
            constexpr std::string_view hex = "0123456789ABCDEF";
            const auto byte = static_cast<unsigned char>(c);
            out += '%';
            out += hex[byte >> 4U];
            out += hex[byte & 0xFU];
        }
    }
    return out;
}

constexpr std::string_view repository = "developerz-ai/universal-lsp";

std::string field_of(const crash::CrashFile* crash, std::string_view key,
                     std::string_view otherwise) {
    const std::string_view value = crash != nullptr ? crash->field(key) : std::string_view{};
    return std::string(value.empty() ? otherwise : value);
}

/// What the crashed process was doing: a request, else a verb, else the process.
std::string crash_doing(const crash::CrashFile* crash) {
    return field_of(crash, "request", field_of(crash, "verb", field_of(crash, "process", "ulsp")));
}

std::string crash_title(const crash::CrashFile* crash) {
    return "Crash: " + field_of(crash, "signal", "unknown") + " in " + crash_doing(crash);
}

std::string crash_text(const crash::CrashFile& file, std::size_t frames) {
    std::string out;
    for (const auto& [key, value] : file.fields) {
        out.append(key).append(": ").append(value).append("\n");
    }
    out += "frames:\n";
    for (std::size_t i = 0; i < file.frames.size() && i < frames; ++i) {
        out.append("  ").append(file.frames[i]).append("\n");
    }
    return out;
}

} // namespace

std::string Redactor::operator()(std::string text) const {
    // A Windows path: a drive letter or a backslash in the home directory.
    const bool windows =
        home_.find('\\') != std::string::npos || (home_.size() > 1 && home_[1] == ':');
    const auto lower = [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    };
    const auto same = [&](char a, char b) {
        if (!windows) {
            return a == b;
        }
        const bool separators = (a == '/' || a == '\\') && (b == '/' || b == '\\');
        return separators || lower(a) == lower(b);
    };
    const auto find = [&](std::string_view what, std::size_t from) {
        const auto it = std::search(text.begin() + static_cast<std::ptrdiff_t>(from), text.end(),
                                    what.begin(), what.end(), same);
        return it == text.end() ? std::string::npos : static_cast<std::size_t>(it - text.begin());
    };
    const auto replace = [&](std::string_view what, std::string_view with, bool word) {
        for (std::size_t at = what.empty() ? std::string::npos : find(what, 0);
             at != std::string::npos; at = find(what, at)) {
            const std::size_t end = at + what.size();
            const bool inside = word && ((at > 0 && word_char(text[at - 1])) ||
                                         (end < text.size() && word_char(text[end])));
            if (inside) {
                at = end;
                continue;
            }
            text.replace(at, what.size(), with);
            at += with.size();
        }
    };
    if (home_.size() > 1) { // "/" is a container's, and everybody's
        replace(home_, "~", false);
    }
    replace(user_, "<user>", true);
    return text;
}

std::string hashed(std::string_view root, std::uint64_t salt) {
    std::string salted = std::to_string(salt);
    salted.append(1, '\0').append(root);
    std::uint64_t h = core::hash64(salted);
    std::string out;
    for (int i = 0; i < 12; ++i, h >>= 4U) {
        out += "0123456789abcdef"[h & 0xFU];
    }
    return out;
}

std::string system_name() {
#if defined(_WIN32)
    return "Windows";
#else
    utsname name{};
    if (::uname(&name) != 0) {
        return "unknown";
    }
    return std::string(name.sysname) + " " + name.release + " " + name.machine;
#endif
}

std::string build_section() {
    return item("version", version_string()) + item("commit", crash::build_commit()) +
           item("build", crash::build_id().empty() ? "unknown" : crash::build_id()) +
           item("platform", crash::build_platform()) + item("system", system_name()) +
           item("cpus", std::to_string(std::thread::hardware_concurrency()));
}

std::string crash_section(const std::vector<crash::CrashFile>& files) {
    if (files.empty()) {
        return "None recorded.\n";
    }
    std::string out;
    for (const auto& file : files) {
        out +=
            "`" + file.name + "`\n\n```text\n" + crash_text(file, file.frames.size()) + "```\n\n";
    }
    out.pop_back();
    return out;
}

std::string daemon_section(std::string_view text, std::uint64_t salt) {
    if (text.starts_with("daemon: not running")) {
        return "Not running.\n";
    }
    if (text.starts_with("daemon: ")) {
        return "Does not answer.\n";
    }
    std::string out;
    while (!text.empty()) {
        const std::string_view line = next_line(text);
        const auto colon = line.find(": ");
        if (colon == std::string_view::npos) {
            continue;
        }
        const std::string_view value = line.substr(colon + 2);
        const auto start = line.find_first_not_of(" -");
        const std::string_view key = line.substr(start, colon - start);
        if (key == "root") {
            out += item("workspace", hashed(value, salt));
            continue;
        }
        if (std::ranges::find(status_keys, key) != status_keys.end() &&
            (number(value) || std::ranges::find(status_words, value) != status_words.end())) {
            out += std::string(line.starts_with("  ") ? "  " : "") + item(key, value);
        }
    }
    return out;
}

std::string settings_section(const fs::path& root) {
    std::string out;
    for (const fs::path& file : {fs::path("ulsp.toml"), fs::path(".ulsp") / "config.toml"}) {
        std::string names;
        std::size_t languages = 0;
        std::size_t layers = 0;
        std::size_t unknown = 0;
        try {
            const auto text = workspace::read_text_if_exists(root / file);
            if (!text) {
                continue;
            }
            for (const auto& [table, content] : workspace::toml::parse(*text, "ulsp.toml")) {
                for (const auto& [key, entry] : content.entries) {
                    constexpr std::array<std::string_view, 6> known{
                        "index.include",      "index.exclude",  "index.extensions",
                        "index.deprioritize", "watch.quiet_ms", "watch.max_wait_ms"};
                    std::string name = table;
                    name.append(".").append(key);
                    const auto it = std::ranges::find(known, name);
                    if (it != known.end()) {
                        names.append(" ").append(*it);
                    } else if (table == "languages") {
                        ++languages;
                    } else if (!table.starts_with("layers.")) {
                        ++unknown;
                    }
                }
                layers += std::size_t{table.starts_with("layers.") ? 1U : 0U};
            }
        } catch (const core::Error& e) {
            names = " unusable (" + std::string(core::to_string(e.code())) + " error)";
        }
        out += item(file.generic_string(), (names.empty() ? "" : names.substr(1) + ", ") +
                                               std::to_string(languages) + " language overrides, " +
                                               std::to_string(layers) + " layers, " +
                                               std::to_string(unknown) + " unknown keys");
    }
    for (const char* variable :
         {"ULSP_CACHE_TTL", "ULSP_DAEMON_IDLE_EXIT_MS", "ULSP_MAX_THREADS", "ULSP_MEMORY_BUDGET",
          "ULSP_WORKSPACE_GRACE_MS", "ULSP_WORKSPACE_IDLE_MS"}) {
        if (std::getenv(variable) != nullptr) {
            out += item("environment", variable);
        }
    }
    return out.empty() ? "None set.\n" : out;
}

std::string log_section(const fs::path& file, const Redactor* names) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) {
        return {};
    }
    const auto size = static_cast<std::size_t>(in.tellg());
    const std::size_t take = std::min(size, log_tail_bytes);
    in.seekg(static_cast<std::streamoff>(size - take));
    std::string tail(take, '\0');
    in.read(tail.data(), static_cast<std::streamsize>(take));
    tail.resize(static_cast<std::size_t>(in.gcount()));

    struct Run {
        LogLine line;
        std::size_t count = 1;
    };

    std::vector<Run> runs;
    for (std::string_view rest = tail; !rest.empty();) {
        auto line = read_log_line(next_line(rest), names);
        if (!line) {
            continue;
        }
        if (!runs.empty() && runs.back().line.text == line->text) {
            ++runs.back().count;
        } else {
            runs.push_back({std::move(*line)});
        }
    }
    std::string out;
    for (std::size_t i = runs.size() - std::min(runs.size(), log_lines); i < runs.size(); ++i) {
        out += runs[i].line.time + " " + runs[i].line.text +
               (runs[i].count > 1 ? " (" + std::to_string(runs[i].count) + " times)" : "") + "\n";
    }
    return out;
}

std::string index_section(const indexer::IndexStats& stats, std::string_view freshness,
                          const Redactor* names) {
    std::string out = item("index", freshness) +
                      item("formats", "index " + std::to_string(cache::ulix_format) + ", marker " +
                                          std::to_string(cache::marker_format)) +
                      item("files", std::to_string(stats.files)) +
                      item("symbols", std::to_string(stats.symbols)) +
                      item("edges", std::to_string(stats.edges)) +
                      "\n| language | files | symbols | parse errors | not parsed | failed |\n"
                      "| --- | --- | --- | --- | --- | --- |\n";
    const auto& ours = analysis::parse::LanguageRegistry::builtin();
    for (const auto& [id, l] : stats.languages) {
        out += "| " + (id == "config" || ours.find_by_name(id) != nullptr ? id : "other");
        for (const std::size_t n : {l.files, l.symbols, l.parse_errors, l.unparsed, l.failed}) {
            out += " | " + std::to_string(n);
        }
        out += " |\n";
    }
    if (names != nullptr && !stats.failures.empty()) {
        out += "\n```text\n";
        for (const auto& failure : stats.failures) {
            out += (*names)(failure.path + ": " + failure.reason) + "\n";
        }
        out += "```\n";
    }
    return out;
}

std::string issue_url(const crash::CrashFile* crash) {
    // A field is cut before it is encoded; the crash's own, below, is cut by frames.
    const auto field = [](std::string_view name, const std::string& value,
                          std::size_t most = max_url_field) {
        return "&" + std::string(name) + "=" +
               percent_encoded(std::string_view(value).substr(0, most));
    };
    // The build that crashed, which an update since may have replaced.
    std::string url =
        "https://github.com/" + std::string(repository) + "/issues/new?template=bug.yml" +
        field("version", field_of(crash, "version", version_string()) + " (commit " +
                             field_of(crash, "commit", crash::build_commit()) + ", build " +
                             field_of(crash, "build", crash::build_id()) + ")") +
        field("env", field_of(crash, "platform", crash::build_platform()) + ", " + system_name());
    if (crash == nullptr) {
        return url;
    }
    url += field("title", crash_title(crash));
    url += field("what", "ulsp crashed (" + field_of(crash, "signal", "unknown") + ") in " +
                             crash_doing(crash) + ".");
    for (std::size_t frames = 24;; frames /= 2) {
        const std::string details = field("crash", crash_text(*crash, frames), max_issue_url);
        if (url.size() + details.size() <= max_issue_url || frames == 0) {
            return url.size() + details.size() <= max_issue_url ? url + details : url;
        }
    }
}

std::string gh_command(const fs::path& file, const crash::CrashFile* crash, Shell shell) {
    const auto word = shell == Shell::powershell ? core::powershell_word : core::shell_word;
    const std::string title =
        crash != nullptr ? crash_title(crash) : "Bug in ulsp " + std::string(version_string());
    return "gh issue create --repo " + std::string(repository) + " --title " + word(title) +
           " --body-file " + word(file.string());
}

std::string what_happened() {
    return "\n## What happened\n\n<!-- What you were doing, what you expected, and what ulsp did "
           "instead. -->\n";
}

} // namespace ulsp::report
