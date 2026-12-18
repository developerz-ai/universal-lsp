// `<state>/install/<client>/record.json`: what install planned for each file,
// and what it can prove it did. The states an entry goes through are described
// in engine/install/installer.hpp. Private to engine/src/install.
#ifndef ULSP_ENGINE_SRC_INSTALL_INSTALL_RECORD_HPP
#define ULSP_ENGINE_SRC_INSTALL_INSTALL_RECORD_HPP

#include "config_file.hpp"
#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"
#include "engine/install/json_edit.hpp"

#include <yyjson.h>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::install {

struct CreatedDir {
    std::filesystem::path path;
    std::string identity;
};

/// What proves which edit a config holds.
struct Generation {
    std::string installed_sha256;
    std::string entry_sha256;
    std::string identity;
};

struct RecordEntry {
    std::filesystem::path file;
    bool existed = false;
    std::string installed_sha256;
    /// The JSON container (e.g. `mcpServers`) did not exist before install.
    bool created_container = false;
    /// Deepest first, recorded once made. Records before this had the planned
    /// paths here, as plain strings: they prove nothing, and are not read.
    std::vector<CreatedDir> created_dirs;
    /// Digest of the ulsp entry as install wrote it: what a later plan would
    /// write may differ (another binary path, another model). Records before
    /// the journal have it for the hook only, hence its JSON name.
    std::string entry_sha256;
    /// Published, as recorded right after. v0.2 records have no such field.
    bool applied = false;
    std::string operation;
    /// The journal: the identity of the staged file and the directory it was
    /// staged in. Empty until just before publication, and again if refused.
    std::string identity;
    std::filesystem::path staging;
    /// While an update replaces the ulsp entry: the edit it replaces, which the
    /// config still holds until the fields above turn out to be published. Gone
    /// once the update is confirmed. The saved original is neither's: it is what
    /// the config was before the first install, whatever was updated since.
    std::optional<Generation> previous;
};

/// `entry` as it was before the update it is in.
inline RecordEntry before_update(RecordEntry entry) {
    if (entry.previous) {
        entry.installed_sha256 = std::move(entry.previous->installed_sha256);
        entry.entry_sha256 = std::move(entry.previous->entry_sha256);
        entry.identity = std::move(entry.previous->identity);
        entry.applied = true; // only a published entry is updated
        entry.staging.clear();
        entry.previous.reset();
    }
    return entry;
}

inline std::string record_json(const std::vector<RecordEntry>& entries) {
    std::string out = "{\"files\":[";
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const RecordEntry& e = entries[i];
        out += i == 0 ? "" : ",";
        out += "{\"path\":" + json_quote(e.file.string()) +
               ",\"existed\":" + (e.existed ? "true" : "false") +
               ",\"applied\":" + (e.applied ? "true" : "false") +
               ",\"operation\":" + json_quote(e.operation) +
               ",\"identity\":" + json_quote(e.identity) +
               ",\"staging\":" + json_quote(e.staging.string()) +
               ",\"installed_sha256\":" + json_quote(e.installed_sha256) +
               ",\"created_container\":" + (e.created_container ? "true" : "false") +
               ",\"raw_sha256\":" + json_quote(e.entry_sha256) + ",\"created_dirs\":[";
        for (std::size_t j = 0; j < e.created_dirs.size(); ++j) {
            out += (j == 0 ? "" : ",") + std::string("{\"path\":") +
                   json_quote(e.created_dirs[j].path.string()) +
                   ",\"identity\":" + json_quote(e.created_dirs[j].identity) + "}";
        }
        out += "]";
        if (e.previous) {
            out +=
                ",\"previous\":{\"installed_sha256\":" + json_quote(e.previous->installed_sha256) +
                ",\"raw_sha256\":" + json_quote(e.previous->entry_sha256) +
                ",\"identity\":" + json_quote(e.previous->identity) + "}";
        }
        out += "}";
    }
    return out + "]}\n";
}

/// Empty when there is no record.
inline core::Result<std::vector<RecordEntry>> load_record(const std::filesystem::path& dir) {
    const auto record = read_config(dir / "record.json");
    if (!record) {
        return core::fail(record.error());
    }
    std::vector<RecordEntry> entries;
    const std::optional<ConfigFile>& file = record.value();
    if (!file) {
        return entries;
    }
    const std::string& text = file->bytes;
    const core::YyjsonDoc doc(yyjson_read(text.data(), text.size(), 0));
    yyjson_val* files = doc ? yyjson_obj_get(yyjson_doc_get_root(doc.get()), "files") : nullptr;
    if (!yyjson_is_arr(files)) {
        return core::fail(core::ConfigError("install::record",
                                            (dir / "record.json").string() + " is corrupt",
                                            "delete that directory and remove the ulsp entry "
                                            "from the client's config by hand"));
    }
    std::size_t index = 0;
    std::size_t count = 0;
    yyjson_val* item = nullptr;
    yyjson_arr_foreach(files, index, count, item) {
        const auto text_of = [](yyjson_val* object, const char* name) -> std::string {
            const char* value = yyjson_get_str(yyjson_obj_get(object, name));
            return value == nullptr ? "" : value;
        };
        const auto field = [&](const char* name) { return text_of(item, name); };
        RecordEntry entry;
        entry.file = field("path");
        entry.installed_sha256 = field("installed_sha256");
        entry.entry_sha256 = field("raw_sha256");
        entry.operation = field("operation");
        entry.identity = field("identity");
        entry.staging = field("staging");
        entry.existed = yyjson_get_bool(yyjson_obj_get(item, "existed"));
        const auto* applied = yyjson_obj_get(item, "applied");
        entry.applied = applied == nullptr || yyjson_get_bool(applied); // v0.2 records
        entry.created_container = yyjson_get_bool(yyjson_obj_get(item, "created_container"));
        if (yyjson_val* previous = yyjson_obj_get(item, "previous"); yyjson_is_obj(previous)) {
            entry.previous =
                Generation{text_of(previous, "installed_sha256"), text_of(previous, "raw_sha256"),
                           text_of(previous, "identity")};
        }
        std::size_t d = 0;
        std::size_t dn = 0;
        yyjson_val* dir_item = nullptr;
        yyjson_arr_foreach(yyjson_obj_get(item, "created_dirs"), d, dn, dir_item) {
            const char* created = yyjson_get_str(yyjson_obj_get(dir_item, "path"));
            const char* identity = yyjson_get_str(yyjson_obj_get(dir_item, "identity"));
            if (created != nullptr && identity != nullptr) {
                entry.created_dirs.push_back({created, identity});
            }
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

} // namespace ulsp::install

#endif // ULSP_ENGINE_SRC_INSTALL_INSTALL_RECORD_HPP
