#include "engine/install/installer.hpp"

#include "config_publication.hpp"
#include "engine/core/handles.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/core/stdio.hpp"
#include "engine/install/diff.hpp"
#include "engine/update/verify.hpp"

#include <yyjson.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <optional>
#include <system_error>

namespace ulsp::install {
namespace fs = std::filesystem;

namespace {

/// One file as install found and left it.
struct RecordEntry {
    fs::path file;
    bool existed = false;
    std::string installed_sha256;
    /// The JSON container (e.g. `mcpServers`) did not exist before install.
    bool created_container = false;
    std::vector<fs::path> created_dirs;
    /// sha256 of a RawJson member's value as install wrote it (the hook): the
    /// value regenerated at uninstall may differ (another binary path, another
    /// model) and still be ours.
    std::string raw_sha256;
    bool applied = false; // published to the client's configuration
    std::string operation;
};

core::IoError io_error(const fs::path& path, const std::string& problem) {
    return core::IoError("install", path.string() + ": " + problem,
                         "check the file's permissions; nothing else was changed");
}

std::optional<std::string> read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return core::read_stream(in);
}

/// A client config: nullopt only when it does not exist. One that exists but
/// cannot be read fails: treating it as absent would overwrite it unsaved.
core::Result<std::optional<std::string>> read_config(const fs::path& path) {
    std::error_code ec;
    const fs::file_status link = fs::symlink_status(path, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) {
        return core::fail(io_error(path, "cannot inspect it (" + ec.message() + ")"));
    }
    if (fs::is_symlink(link)) {
        return core::fail(io_error(path, "is a symbolic link; install edits regular files only "
                                         "(edit the file it points at by hand)"));
    }
    if (!fs::exists(link)) {
        return std::optional<std::string>{};
    }
    std::optional<std::string> text =
        fs::is_regular_file(path, ec) ? read_file(path) : std::nullopt;
    if (!text) {
        return core::fail(io_error(path, "exists but cannot be read"));
    }
    return text;
}

/// Staged in a private directory beside `path` (never a fixed name that may
/// already hold someone's file), then renamed over it; an existing file keeps
/// its permissions (~/.claude.json is often 0600, and must stay so).
core::Result<std::monostate> write_file(const fs::path& path, std::string_view bytes) {
    try {
        const core::PrivateDir staging(path.parent_path(), ".ulsp-install-");
        const fs::path staged = staging.path() / path.filename();
        {
            std::ofstream out(staged, std::ios::binary | std::ios::trunc);
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            out.close();
            if (!out) {
                return core::fail(io_error(staged, "cannot write"));
            }
        }
        core::replace_file(staged, path);
    } catch (const core::IoError& e) {
        return core::fail(io_error(path, e.problem()));
    }
    return std::monostate{};
}

/// Apply a config change to the captured contents, preserving a competing save.
core::Result<std::monostate>
write_config(const fs::path& path, std::optional<std::string_view> bytes,
             const std::optional<std::string>& expected, const fs::path& recovery = {},
             std::string* report = nullptr, std::string_view operation = {}) {
    try {
        ConfigPublication publication(path, bytes, recovery, operation);
        if (expected) {
            if (auto captured = publication.capture(*expected); !captured) {
                return captured;
            }
        }
        const auto done = publication.finish();
        if (done && report != nullptr && expected) {
            *report += "kept the previous " + path.string() + " at " +
                       publication.backup().string() + "\n";
        }
        return done;
    } catch (const core::IoError& e) {
        return core::fail(e);
    }
}

fs::path record_dir(const fs::path& records, const ClientPlan& plan) {
    return records / plan.client;
}

std::string record_json(const std::vector<RecordEntry>& entries) {
    std::string out = "{\"files\":[";
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const RecordEntry& e = entries[i];
        out += i == 0 ? "" : ",";
        out += "{\"path\":" + json_quote(e.file.string()) +
               ",\"existed\":" + (e.existed ? "true" : "false") +
               ",\"applied\":" + (e.applied ? "true" : "false") +
               ",\"operation\":" + json_quote(e.operation) +
               ",\"installed_sha256\":" + json_quote(e.installed_sha256) +
               ",\"created_container\":" + (e.created_container ? "true" : "false") +
               ",\"raw_sha256\":" + json_quote(e.raw_sha256) + ",\"created_dirs\":[";
        for (std::size_t j = 0; j < e.created_dirs.size(); ++j) {
            out += (j == 0 ? "" : ",") + json_quote(e.created_dirs[j].string());
        }
        out += "]}";
    }
    return out + "]}\n";
}

core::Result<std::vector<RecordEntry>> load_record(const fs::path& dir) {
    const auto record = read_config(dir / "record.json");
    if (!record) {
        return core::fail(record.error());
    }
    const auto& text = record.value();
    if (!text) {
        return std::vector<RecordEntry>{};
    }
    const core::YyjsonDoc doc(yyjson_read(text->data(), text->size(), 0));
    yyjson_val* files = doc ? yyjson_obj_get(yyjson_doc_get_root(doc.get()), "files") : nullptr;
    if (!yyjson_is_arr(files)) {
        return core::fail(core::ConfigError("install::record",
                                            (dir / "record.json").string() + " is corrupt",
                                            "delete that directory and remove the ulsp entry "
                                            "from the client's config by hand"));
    }
    std::vector<RecordEntry> entries;
    std::size_t index = 0;
    std::size_t count = 0;
    yyjson_val* item = nullptr;
    yyjson_arr_foreach(files, index, count, item) {
        RecordEntry entry;
        const char* path = yyjson_get_str(yyjson_obj_get(item, "path"));
        const char* sha = yyjson_get_str(yyjson_obj_get(item, "installed_sha256"));
        entry.file = path == nullptr ? fs::path{} : fs::path(path);
        entry.installed_sha256 = sha == nullptr ? "" : sha;
        const char* raw = yyjson_get_str(yyjson_obj_get(item, "raw_sha256"));
        entry.raw_sha256 = raw == nullptr ? "" : raw;
        const char* operation = yyjson_get_str(yyjson_obj_get(item, "operation"));
        entry.operation = operation == nullptr ? "" : operation;
        entry.existed = yyjson_get_bool(yyjson_obj_get(item, "existed"));
        const auto* applied = yyjson_obj_get(item, "applied");
        entry.applied = applied == nullptr || yyjson_get_bool(applied); // older records
        entry.created_container = yyjson_get_bool(yyjson_obj_get(item, "created_container"));
        std::size_t d = 0;
        std::size_t dn = 0;
        yyjson_val* dir_item = nullptr;
        yyjson_arr_foreach(yyjson_obj_get(item, "created_dirs"), d, dn, dir_item) {
            if (const char* created = yyjson_get_str(dir_item)) {
                entry.created_dirs.emplace_back(created);
            }
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

std::vector<fs::path> missing_dirs(const fs::path& file) {
    std::vector<fs::path> missing;
    std::error_code error;
    for (fs::path dir = file.parent_path(); !dir.empty() && !fs::exists(dir, error);
         dir = dir.parent_path()) {
        missing.push_back(dir);
        if (dir == dir.parent_path()) {
            break;
        }
    }
    return missing; // deepest first
}

core::Result<std::string> apply_edit(const FileEdit& edit, std::string_view text) {
    if (const auto* json = std::get_if<JsonEdit>(&edit.edit)) {
        if (const auto* raw = std::get_if<RawJson>(&json->value)) {
            core::Result<bool> taken = has_member(text, json->path, json->name);
            if (taken && taken.value()) {
                return core::fail(core::ConfigError(
                    "install", "hooks." + json->name + " already lists hooks of your own",
                    "add the entry of packaging/agents/claude-code/hooks.json to that list by "
                    "hand (ulsp never rewrites a list it did not create)"));
            }
            return insert_member(text, json->path, json->name, *raw);
        }
        return insert_member(text, json->path, json->name, std::get<FlatObject>(json->value));
    }
    const auto& block = std::get<BlockEdit>(edit.edit);
    if (!block.conflict.empty() && !has_block(text, block.markers) &&
        text.find(block.conflict) != std::string_view::npos) {
        return core::fail(core::ConfigError(
            "install", "'" + block.conflict + "' is already configured",
            "it was not written by `ulsp install`; remove it by hand or leave it"));
    }
    return append_block(text, block.markers, block.body);
}

enum class RawOwner : std::uint8_t { absent, ours, other };

RawOwner raw_owner(const FileEdit& edit, std::string_view text, std::string_view recorded_sha256) {
    const auto* json = std::get_if<JsonEdit>(&edit.edit);
    if (json == nullptr || !std::holds_alternative<RawJson>(json->value)) {
        return RawOwner::absent;
    }
    const auto now = member_value(text, json->path, json->name);
    const auto value = now ? now.value() : std::nullopt;
    if (!value) {
        return RawOwner::absent;
    }
    return update::sha256_hex(*value) == recorded_sha256 ? RawOwner::ours : RawOwner::other;
}

/// Removes only the ulsp entry, for a file that changed after install.
core::Result<std::string> unapply_edit(const FileEdit& edit, std::string_view text,
                                       bool created_container, std::string_view raw_sha256) {
    if (const auto* json = std::get_if<JsonEdit>(&edit.edit)) {
        if (raw_owner(edit, text, raw_sha256) == RawOwner::other) {
            return std::string(text); // the user's list now: left alone, reported
        }
        core::Result<std::string> out = remove_member(text, json->path, json->name);
        if (!out || !created_container || json->path.empty()) {
            return out;
        }
        core::Result<bool> empty = is_empty_object(out.value(), json->path);
        if (!empty || !empty.value()) {
            return out;
        }
        const std::span<const std::string> parent(json->path.data(), json->path.size() - 1);
        return remove_member(out.value(), parent, json->path.back());
    }
    return remove_block(text, std::get<BlockEdit>(edit.edit).markers);
}

core::Result<bool> container_exists(const FileEdit& edit, std::string_view text) {
    const auto* json = std::get_if<JsonEdit>(&edit.edit);
    if (json == nullptr || json->path.empty()) {
        return true;
    }
    const std::span<const std::string> parent(json->path.data(), json->path.size() - 1);
    return has_member(text, parent, json->path.back());
}

const FileEdit* edit_for(const ClientPlan& plan, const fs::path& file) {
    const auto it = std::ranges::find(plan.edits, file, &FileEdit::file);
    return it == plan.edits.end() ? nullptr : &*it;
}

} // namespace

core::Result<std::string> install_client(const ClientPlan& plan, const fs::path& records,
                                         bool dry_run) try {
    const ClientInstallLock lease(
        records.parent_path() / (records.filename().string() + "-locks") / plan.client, dry_run);
    const fs::path dir = record_dir(records, plan);
    std::error_code error;
    if (fs::exists(dir / "record.json", error)) {
        return "ulsp is already installed for " + plan.client + " (record: " + dir.string() +
               "); `ulsp uninstall --client " + plan.client + "` first to reinstall\n";
    }
    std::vector<RecordEntry> entries;
    std::vector<std::optional<std::string>> originals;
    std::vector<std::string> results;
    std::string report;
    for (const FileEdit& edit : plan.edits) {
        core::Result<std::optional<std::string>> read = read_config(edit.file);
        if (!read) {
            return core::fail(read.error());
        }
        const std::optional<std::string> before = std::move(read).value();
        core::Result<std::string> after = apply_edit(edit, before.value_or(""));
        if (!after) {
            return core::fail(core::ConfigError("install",
                                                edit.file.string() + ": " + after.error().problem(),
                                                after.error().fix()));
        }
        core::Result<bool> had_container = container_exists(edit, before.value_or(""));
        if (!had_container) {
            return core::fail(had_container.error());
        }
        report += unified_diff(edit.file.string(), before.value_or(""), after.value());
        const auto* json = std::get_if<JsonEdit>(&edit.edit);
        const auto* raw = json == nullptr ? nullptr : std::get_if<RawJson>(&json->value);
        entries.push_back({edit.file,
                           before.has_value(),
                           update::sha256_hex(after.value()),
                           !had_container.value(),
                           missing_dirs(edit.file),
                           raw == nullptr ? "" : update::sha256_hex(raw->text),
                           false,
                           {}});
        originals.push_back(before);
        results.push_back(std::move(after).value());
    }
    if (dry_run) {
        return report + "dry run: nothing written\n";
    }
    fs::create_directories(dir, error);
    if (error) {
        return core::fail(io_error(dir, "cannot create the install record directory"));
    }
    fs::permissions(dir, fs::perms::owner_all, error);
    if (error) {
        return core::fail(io_error(dir, "cannot protect the install record directory"));
    }
    const auto operation = config_operation_id();
    for (auto& entry : entries) {
        entry.operation = operation;
    }
    if (auto ok = write_config(dir / "record.json", record_json(entries), std::nullopt); !ok) {
        return core::fail(ok.error());
    }
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (const std::optional<std::string>& original = originals[i]; original) {
            const fs::path saved = dir / (std::to_string(i) + ".orig");
            if (auto ok = write_file(saved, *original); !ok) {
                return core::fail(ok.error());
            }
        }
    }
    std::string done;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto retry =
            "run `ulsp uninstall --client " + plan.client + "` to undo the files already written";
        fs::create_directories(entries[i].file.parent_path(), error);
        if (error) {
            return core::fail(core::IoError("install",
                                            entries[i].file.string() +
                                                ": cannot create its directory (" +
                                                error.message() + ")",
                                            retry));
        }
        if (auto ok = write_config(entries[i].file, results[i], originals[i],
                                   records.parent_path() / "recoveries", &done, operation);
            !ok) {
            return core::fail(core::IoError("install", ok.error().problem(), retry));
        }
        entries[i].applied = true;
        if (auto ok = write_file(dir / "record.json", record_json(entries)); !ok) {
            return core::fail(
                core::IoError("install",
                              "wrote " + entries[i].file.string() +
                                  " but could not record the edit: " + ok.error().problem(),
                              "run `ulsp uninstall --client " + plan.client +
                                  "` to recover unchanged published edits"));
        }
        done += "wrote " + entries[i].file.string() + "\n";
    }
    return done + "next: " + plan.next_steps + "\n";
} catch (const core::IoError& error) {

    return core::fail(error);
}

core::Result<std::string> uninstall_client(const ClientPlan& plan, const fs::path& records,
                                           bool dry_run) try {
    const ClientInstallLock lease(
        records.parent_path() / (records.filename().string() + "-locks") / plan.client, dry_run);
    const fs::path dir = record_dir(records, plan);
    core::Result<std::vector<RecordEntry>> loaded = load_record(dir);
    if (!loaded) {
        return core::fail(loaded.error());
    }
    std::vector<RecordEntry> entries = std::move(loaded).value();
    const bool recorded = !entries.empty();
    if (!recorded) {
        for (const FileEdit& edit : plan.edits) {
            const auto* json = std::get_if<JsonEdit>(&edit.edit);
            if (json != nullptr && std::holds_alternative<RawJson>(json->value)) {
                continue; // without an ownership record, a hook list is always the user's
            }
            entries.push_back({edit.file, true, "", false, {}, "", true, {}});
        }
    }
    std::string report;
    std::string done;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const RecordEntry& entry = entries[i];
        core::Result<std::optional<std::string>> read = read_config(entry.file);
        if (!read) {
            return core::fail(read.error());
        }
        std::optional<std::string> current = std::move(read).value();
        if (!current && recorded && !dry_run) {
            const auto original = entry.existed ? dir / (std::to_string(i) + ".orig") : fs::path{};
            if (auto recovered =
                    recover_config(entry.file, entry.installed_sha256, original, entry.operation);
                !recovered) {
                return core::fail(recovered.error());
            }
            read = read_config(entry.file);
            if (!read) {
                return core::fail(read.error());
            }
            current = std::move(read).value();
        }
        if (!current) {
            continue; // already gone
        }
        const bool installed = recorded && update::sha256_hex(*current) == entry.installed_sha256;
        const FileEdit* edit = edit_for(plan, entry.file);
        const bool owns_hook =
            edit != nullptr && raw_owner(*edit, *current, entry.raw_sha256) == RawOwner::ours;
        if (!entry.applied && !installed && !owns_hook) {
            continue;
        }
        std::optional<std::string> target; // nullopt: delete the file
        if (installed) {
            if (entry.existed) {
                target = read_file(dir / (std::to_string(i) + ".orig"));
                if (!target) {
                    return core::fail(io_error(dir / (std::to_string(i) + ".orig"),
                                               "the saved original is missing"));
                }
            }
        } else {
            if (edit == nullptr) {
                done +=
                    "left " + entry.file.string() + " unchanged: remove its ulsp entry by hand\n";
                continue;
            }
            core::Result<std::string> stripped =
                unapply_edit(*edit, *current, entry.created_container, entry.raw_sha256);
            if (!stripped) {
                return core::fail(io_error(entry.file, stripped.error().problem()));
            }
            target = std::move(stripped).value();
            if (raw_owner(*edit, *current, entry.raw_sha256) == RawOwner::other) {
                done += entry.file.string() + ": hooks.PreToolUse changed since install; left " +
                        "unchanged: remove the ulsp hook from it by hand\n";
                continue;
            }
            if (recorded) {
                done +=
                    entry.file.string() + " changed since install: removed only the ulsp entry\n";
            }
        }
        report += unified_diff(entry.file.string(), *current, target.value_or(""));
        if (dry_run || target == current) {
            continue;
        }
        const auto bytes = target ? std::optional<std::string_view>(*target) : std::nullopt;
        if (auto ok = write_config(entry.file, bytes, current, records.parent_path() / "recoveries",
                                   &done, entry.operation);
            !ok) {
            return core::fail(ok.error());
        }
        if (!target) {
            std::error_code error;
            for (const fs::path& created : entry.created_dirs) {
                if (fs::is_empty(created, error)) {
                    fs::remove(created, error);
                }
            }
        }
        done += "restored " + entry.file.string() + "\n";
    }
    if (dry_run) {
        return report + "dry run: nothing written\n";
    }
    std::error_code error;
    fs::remove_all(dir, error);
    if (done.empty()) {
        return "ulsp was not installed for " + plan.client + "\n";
    }
    return done;
} catch (const core::IoError& error) {

    return core::fail(error);
}

} // namespace ulsp::install
