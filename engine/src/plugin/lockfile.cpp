#include "engine/plugin/lockfile.hpp"

#include "engine/core/error.hpp"
#include "workspace/read_text.hpp"
#include "workspace/toml_lite.hpp"

#include <algorithm>

namespace ulsp::plugin {
namespace {

constexpr std::string_view table_prefix = "plugin.";

[[noreturn]] void fail(std::string_view source, unsigned line, const std::string& problem,
                       const std::string& fix) {
    throw core::ConfigError(std::string(source) + ":" + std::to_string(line), problem,
                            fix + " (format: engine/include/engine/plugin/lockfile.hpp)");
}

const std::string& text_key(const workspace::toml::Table& table, std::string_view table_name,
                            std::string_view key, std::string_view source) {
    const workspace::toml::Entry* entry = table.find(key);
    if (entry == nullptr) {
        fail(source, table.line, "[" + std::string(table_name) + "] has no " + std::string(key),
             "add " + std::string(key) + " = \"...\"");
    }
    const auto* text = std::get_if<std::string>(&entry->value);
    if (text == nullptr) {
        fail(source, entry->line,
             std::string(key) + " must be a string, got " +
                 std::string(workspace::toml::type_name(entry->value)),
             "quote it");
    }
    return *text;
}

bool hex_id(std::string_view s) {
    return (s.size() == 40 || s.size() == 64) && std::all_of(s.begin(), s.end(), [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}

} // namespace

Lockfile parse_lockfile(std::string_view text, std::string_view source) {
    const workspace::toml::Document doc = workspace::toml::parse(text, source);
    const workspace::toml::Table& root = doc.at("");
    const workspace::toml::Entry* version = root.find("version");
    if (version == nullptr || !std::holds_alternative<std::int64_t>(version->value) ||
        std::get<std::int64_t>(version->value) != 1) {
        fail(source, version == nullptr ? 1 : version->line, "version must be 1",
             "start the file with `version = 1`; a newer ulsp writes newer versions");
    }
    for (const auto& [key, entry] : root.entries) {
        if (key != "version") {
            fail(source, entry.line, "unknown top-level key '" + key + "'",
                 "only `version` lives outside a [plugin.<name>] table");
        }
    }
    Lockfile out;
    for (const auto& [name, table] : doc) {
        if (name.empty()) {
            continue;
        }
        if (!name.starts_with(table_prefix) || name.size() == table_prefix.size() ||
            name.find('.', table_prefix.size()) != std::string::npos) {
            fail(source, table.line, "unknown table [" + name + "]",
                 "each plugin is one [plugin.<name>] table");
        }
        for (const auto& [key, entry] : table.entries) {
            if (key != "git" && key != "commit") {
                fail(source, entry.line,
                     std::string("unknown key '")
                         .append(key)
                         .append("' in [")
                         .append(name)
                         .append("]"),
                     "a plugin entry has exactly git and commit");
            }
        }
        LockedPlugin plugin{.name = name.substr(table_prefix.size()),
                            .git = text_key(table, name, "git", source),
                            .commit = text_key(table, name, "commit", source)};
        if (!plugin.git.starts_with("https://") || plugin.git.size() == 8) {
            fail(source, table.find("git")->line,
                 "git = \"" + plugin.git + "\" is not an https URL",
                 "pin plugins by an https:// clone URL");
        }
        if (!hex_id(plugin.commit)) {
            fail(source, table.find("commit")->line,
                 "commit = \"" + plugin.commit + "\" is not a full lowercase commit id",
                 "write all 40 (or 64) hex digits; a tag or short hash can move");
        }
        out.plugins.push_back(std::move(plugin));
    }
    return out; // doc is a map ordered by table name, so plugins are sorted
}

std::optional<Lockfile> load_lockfile(const std::filesystem::path& workspace_root) {
    const auto path = workspace_root / "ulsp.lock";
    const auto text = workspace::read_text_if_exists(path);
    if (!text.has_value()) {
        return std::nullopt;
    }
    return parse_lockfile(*text, path.generic_string());
}

} // namespace ulsp::plugin
