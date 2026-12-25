#include "engine/install/project_entry.hpp"

#include "config_file.hpp"
#include "config_publication.hpp"
#include "config_recovery.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/shell_word.hpp"
#include "engine/install/diff.hpp"
#include "file_edit.hpp"
#include "json_scan.hpp"

#include <yyjson.h>

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

using State = cli::ProjectEntry::State;

constexpr std::string_view kPackage = "@developerz.ai/ulsp";

/// Where the entry is in the file.
std::array<std::string, 2> entry_path() {
    return {"mcpServers", "ulsp"};
}

FileEdit entry_edit(const fs::path& root) {
    const auto [servers, ulsp] = entry_path();
    return {root / ".mcp.json", JsonEdit{{servers}, ulsp, shared_entry()}};
}

core::ConfigError wrong(const fs::path& file, const std::string& problem, std::string fix) {
    return {"ulsp install --project", file.string() + ": " + problem, std::move(fix)};
}

/// `ulsp` of `/opt/bin/ulsp` and of `C:\bin\ulsp.exe`, on any system: the file came from
/// somebody else's.
std::string_view program(std::string_view command) {
    if (const auto slash = command.find_last_of("/\\"); slash != std::string_view::npos) {
        command.remove_prefix(slash + 1);
    }
    for (const std::string_view extension : {".exe", ".cmd"}) {
        if (command.ends_with(extension)) {
            command.remove_suffix(extension.size());
        }
    }
    return command;
}

/// What `sh -c` was given by an earlier version: ulsp when it is there, else the package by
/// whatever fetches it.
bool earlier_wording(std::string_view script) {
    constexpr std::string_view installed =
        "command -v ulsp >/dev/null && exec ulsp serve --mcp; exec ";
    const std::string fetched = " " + std::string(kPackage) + "@latest serve --mcp";
    return script.size() > installed.size() + fetched.size() && script.starts_with(installed) &&
           script.ends_with(fetched);
}

State started_by(std::string_view command, std::span<const std::string> args) {
    const auto name = program(command);
    if (name == "sh" && args.size() == 2 && args[0] == "-c") {
        return args[1] == kSharedLaunch   ? State::shared
               : earlier_wording(args[1]) ? State::reworded
                                          : State::own;
    }
    const auto serves = [](std::span<const std::string> rest) {
        return rest.size() == 2 && rest[0] == "serve" && rest[1] == "--mcp";
    };
    if (name == "ulsp") {
        return serves(args) ? State::needs_ulsp : State::own;
    }
    if (name == "npx" || name == "bunx") {
        if (!args.empty() && (args[0] == "-y" || args[0] == "--yes")) {
            args = args.subspan(1);
        }
        // A pinned version is somebody's choice.
        if (!args.empty() &&
            (args[0] == kPackage || args[0] == std::string(kPackage) + "@latest") &&
            serves(args.subspan(1))) {
            return State::fetches;
        }
    }
    return State::own;
}

/// `text` with the shared entry in it: a new one last, an older one in its place, followed by
/// what else that holds.
core::Result<std::string> with_entry(const FileEdit& edit, std::string_view text,
                                     const std::optional<std::string>& older) {
    if (!older) {
        return apply_edit(edit, text);
    }
    core::Result<std::string> out = replace_entry(edit, text);
    const auto members = detail::walk(*older, {});
    if (!members) {
        return core::fail(members.error());
    }
    const FlatObject ours = shared_entry();
    for (const detail::Member& member : members.value().objects.front().members) {
        if (out && std::ranges::find(ours, member.key, &Field::key) == ours.end()) {
            out = insert_member(
                out.value(), entry_path(), member.key,
                RawJson{older->substr(member.value_begin, member.value_end - member.value_begin)});
        }
    }
    return out;
}

/// Nothing but an empty `mcpServers` is left in `text`.
bool holds_nothing(std::string_view text) {
    const auto path = entry_path();
    const auto rest = remove_member(text, {}, path[0]);
    const auto empty = is_empty_object(text, std::span(path).first(1));
    if (!rest || !empty || !empty.value()) {
        return false;
    }
    std::string bare = rest.value();
    std::erase_if(bare, [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; });
    return bare == "{}";
}

struct Found {
    std::optional<ConfigFile> file;
    std::optional<std::string> entry;
};

core::Result<Found> read_entry(const FileEdit& edit) {
    auto read = read_config(edit.file);
    if (!read) {
        return core::fail(read.error());
    }
    Found found{std::move(read).value(), {}};
    if (found.file) {
        auto entry = entry_text(edit, found.file->bytes);
        if (!entry) {
            return core::fail(wrong(edit.file, entry.error().problem(), entry.error().fix()));
        }
        found.entry = std::move(entry).value();
    }
    return found;
}

/// Gives the file's name to `bytes`, or takes it away when there are none; `report` says where
/// the one before is kept. Only the file that was read is replaced.
core::Result<std::monostate> publish(const fs::path& file, const std::optional<ConfigFile>& before,
                                     std::optional<std::string_view> bytes,
                                     const fs::path& recoveries, std::string& report) {
    try {
        ConfigPublication publication(file, bytes, recoveries, config_operation_id());
        if (before) {
            if (auto ok = publication.capture(before->bytes, before->identity); !ok) {
                return ok;
            }
        }
        if (auto ok = publication.finish(); !ok) {
            return ok;
        }
        if (before) {
            report += "kept the previous " + file.string() + " at " +
                      publication.backup().string() + "\n";
        }
        return std::monostate{};
    } catch (const core::IoError& refused) { // its directory cannot be staged in
        return core::fail(refused);
    }
}

/// Before anything else: what an edit that was killed left of the file. A `dry_run`
/// only says where that is.
core::Result<std::string> recover(const fs::path& file, const fs::path& recoveries, bool dry_run) {
    if (!dry_run) {
        return recover_leftovers(file, recoveries);
    }
    const auto leftover = leftover_of(file);
    return leftover ? "an interrupted edit of " + file.string() + " left what it held before at " +
                          leftover->previous.string() + "; it is recovered first\n"
                    : std::string();
}

} // namespace

FlatObject shared_entry() {
    return {{"type", std::string("stdio")},
            {"command", std::string("sh")},
            {"args", std::vector<std::string>{"-c", std::string(kSharedLaunch)}}};
}

namespace {

/// `command` and `args` of the entry `value` (JSON); nullopt when it is not made of those.
std::optional<std::vector<std::string>> words_of(std::string_view value) {
    const core::YyjsonDoc doc(
        yyjson_read(value.data(), value.size(),
                    YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_ALLOW_TRAILING_COMMAS));
    auto* const entry = doc ? yyjson_doc_get_root(doc.get()) : nullptr;
    auto* const command = yyjson_obj_get(entry, "command");
    auto* const args = yyjson_obj_get(entry, "args");
    if (!yyjson_is_str(command) || !yyjson_is_arr(args)) {
        return std::nullopt;
    }
    std::vector<std::string> given{{yyjson_get_str(command), yyjson_get_len(command)}};
    yyjson_arr_iter it = yyjson_arr_iter_with(args);
    while (auto* const arg = yyjson_arr_iter_next(&it)) {
        if (!yyjson_is_str(arg)) {
            return std::nullopt;
        }
        given.emplace_back(yyjson_get_str(arg), yyjson_get_len(arg));
    }
    return given;
}

} // namespace

State what_starts(std::string_view value) {
    const auto words = words_of(value);
    return words ? started_by(words->front(), std::span(*words).subspan(1)) : State::own;
}

std::string command_line_of(std::string_view value) {
    std::string out;
    for (const std::string& word : words_of(value).value_or(std::vector<std::string>{})) {
        out += (out.empty() ? "" : " ") + core::shell_word(word);
    }
    return out;
}

cli::ProjectEntry project_entry(const fs::path& root) {
    const FileEdit edit = entry_edit(root);
    const auto found = read_entry(edit);
    if (!found) {
        return {State::unreadable, edit.file, found.error().problem()};
    }
    const auto& [file, entry] = found.value();
    const auto leftover = leftover_of(edit.file).value_or(Leftover{{}, true});
    return {!file    ? leftover.finished ? State::no_file : State::interrupted
            : !entry ? State::absent
                     : what_starts(*entry),
            edit.file,
            {},
            leftover.previous,
            entry ? command_line_of(*entry) : ""};
}

core::Result<std::string> install_project(const fs::path& root, const fs::path& recoveries,
                                          bool dry_run) {
    const FileEdit edit = entry_edit(root);
    const auto recovered = recover(edit.file, recoveries, dry_run);
    if (!recovered) {
        return core::fail(recovered.error());
    }
    const auto found = read_entry(edit);
    if (!found) {
        return core::fail(found.error());
    }
    const auto& [file, entry] = found.value();
    const State state = entry ? what_starts(*entry) : State::absent;
    if (state == State::shared) {
        return recovered.value() + edit.file.string() +
               " already starts ulsp for everyone who works here\n";
    }
    if (state == State::own) {
        return core::fail(wrong(edit.file, "its ulsp entry starts something else",
                                "leave it, or remove it and run `ulsp install --project` again"));
    }
    const std::string before = file ? file->bytes : "";
    const auto after = with_entry(edit, before, entry);
    if (!after) {
        return core::fail(wrong(edit.file, after.error().problem(), after.error().fix()));
    }
    if (dry_run) {
        return recovered.value() + unified_diff(edit.file.string(), before, after.value()) +
               "dry run: nothing written\n";
    }
    std::string report =
        recovered.value() + (entry ? "updated " : "wrote ") + edit.file.string() + "\n";
    if (auto ok = publish(edit.file, file, after.value(), recoveries, report); !ok) {
        return core::fail(ok.error());
    }
    return report + "next: commit it; an agent that reads .mcp.json (Claude Code does) then starts "
                    "ulsp for everyone who works here, installed or not\n";
}

core::Result<std::string> uninstall_project(const fs::path& root, const fs::path& recoveries,
                                            bool dry_run) {
    const FileEdit edit = entry_edit(root);
    const auto recovered = recover(edit.file, recoveries, dry_run);
    if (!recovered) {
        return core::fail(recovered.error());
    }
    const auto found = read_entry(edit);
    if (!found) {
        return core::fail(found.error());
    }
    const auto& [file, entry] = found.value();
    if (!file || !entry) {
        return recovered.value() + edit.file.string() + " has no ulsp entry\n";
    }
    if (what_starts(*entry) == State::own) {
        return recovered.value() + "left " + edit.file.string() +
               " unchanged: its ulsp entry starts something else; if you do not want it, remove "
               "it by hand\n";
    }
    const auto stripped = remove_entry(edit, file->bytes, false);
    if (!stripped) {
        return core::fail(wrong(edit.file, stripped.error().problem(), stripped.error().fix()));
    }
    const bool empty = holds_nothing(stripped.value());
    if (dry_run) {
        return recovered.value() +
               unified_diff(edit.file.string(), file->bytes, empty ? "" : stripped.value()) +
               "dry run: nothing written\n";
    }
    std::string report =
        recovered.value() + (empty ? "removed " + edit.file.string() + ": it held nothing else\n"
                                   : "took ulsp out of " + edit.file.string() + "\n");
    if (auto ok = publish(edit.file, file,
                          empty ? std::nullopt : std::optional<std::string_view>(stripped.value()),
                          recoveries, report);
        !ok) {
        return core::fail(ok.error());
    }
    return report;
}

} // namespace ulsp::install
