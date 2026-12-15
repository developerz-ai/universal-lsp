#include "engine/plugin/lockfile.hpp"

#include "engine/core/error.hpp"
#include "workspace/read_text.hpp"
#include "workspace/toml_lite.hpp"

#include <algorithm>
#include <array>
#include <optional>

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

constexpr std::string_view content_prefix = "sha256:";
constexpr std::array<std::string_view, 4> keys{"git", "ref", "commit", "content"};

bool lower_hex(std::string_view s) {
    return std::all_of(s.begin(), s.end(),
                       [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

/// The host of `host[:port]` — letters, digits, `.` and `-`, or a bracketed
/// IPv6 literal, then an optional all-digit port — or nothing when the text
/// is anything else: `user:password`, for one.
std::optional<std::string_view> host_of(std::string_view authority) noexcept {
    std::string_view host = authority.substr(0, authority.find(':'));
    if (authority.starts_with('[')) {
        const std::size_t close = authority.find(']');
        if (close == std::string_view::npos) {
            return std::nullopt;
        }
        host = authority.substr(0, close + 1);
    } else if (host.empty() || !std::all_of(host.begin(), host.end(), [](char c) {
                   return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                          (c >= '0' && c <= '9') || c == '.' || c == '-';
               })) {
        return std::nullopt;
    }
    const std::string_view port = authority.substr(host.size());
    if (!port.empty() &&
        (port.front() != ':' || port.size() == 1 ||
         !std::all_of(port.begin() + 1, port.end(), [](char c) { return c >= '0' && c <= '9'; }))) {
        return std::nullopt;
    }
    return host;
}

} // namespace

bool is_source_url(std::string_view url) noexcept {
    // Written back between quotes, and fetched as is: no space, quote, backslash,
    // query, fragment or user:password@.
    if (std::any_of(url.begin(), url.end(), [](char c) {
            return c <= ' ' || c == '"' || c == '\\' || c == '?' || c == '#' || c == '@' ||
                   c == 0x7F;
        })) {
        return false;
    }
    // What sits where the host belongs must be a host: `user:password` there
    // (its '@' swallowed by a '/' in the password) would be checked in.
    const std::size_t start = url.find("://") == std::string_view::npos ? 0 : url.find("://") + 3;
    const std::optional<std::string_view> host =
        host_of(url.substr(start, url.find('/', start) - start));
    if (!host.has_value()) {
        return false;
    }
    if (url.starts_with("https://")) {
        return true;
    }
    return url.starts_with("http://") &&
           (*host == "localhost" || *host == "127.0.0.1" || *host == "[::1]");
}

bool is_ref_name(std::string_view ref) noexcept {
    // Git's own rules for a ref name, as far as they keep it one URL path.
    if (ref.empty() || ref.size() > 255 || ref.front() == '/' || ref.front() == '-' ||
        ref.back() == '/' || ref.find("..") != std::string_view::npos ||
        ref.find("//") != std::string_view::npos) {
        return false;
    }
    return std::all_of(ref.begin(), ref.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '.' || c == '_' || c == '-' || c == '/' || c == '+';
    });
}

std::string redacted_url(std::string_view text) {
    const std::string_view hidden = "<redacted>";
    const std::size_t scheme = text.find("://");
    const std::size_t start = scheme == std::string_view::npos ? 0 : scheme + 3;
    const std::size_t end = std::min(text.find_first_of("/?#", start), text.size());
    const std::string_view authority = text.substr(start, end - start);
    const std::string_view rest = text.substr(end);
    const std::size_t later_at = rest.find('@');
    // A path is shown, a query or fragment never.
    const auto shown = [&](std::string_view host) {
        const std::size_t query = rest.find_first_of("?#");
        std::string out(text.substr(0, start));
        out.append(host).append(rest.substr(0, query));
        return query == std::string_view::npos ? out : out.append("?").append(hidden);
    };
    if (const std::size_t at = authority.rfind('@'); at != std::string_view::npos) {
        // user:password@host. A second '@' further on means the password may
        // hold a '/', and what looks like the host is part of it.
        return later_at == std::string_view::npos
                   ? shown(std::string(hidden).append(authority.substr(at)))
                   : std::string(hidden);
    }
    if (later_at == std::string_view::npos) {
        return shown(authority);
    }
    // An '@' after the authority is `<url>@<ref>` — or the end of a password
    // holding '/', '?' or '#', whose start then sits where the host should be.
    // Shown only when that place holds what can only be a host.
    const std::optional<std::string_view> host = host_of(authority);
    const bool plain = scheme != std::string_view::npos && host.has_value() &&
                       (host->starts_with('[') || host->find('.') != std::string_view::npos ||
                        *host == "localhost") &&
                       rest.find_first_of("?#") > later_at;
    return plain ? shown(authority) : std::string(hidden);
}

bool is_commit_id(std::string_view text) noexcept {
    return (text.size() == 40 || text.size() == 64) && lower_hex(text);
}

Lockfile parse_lockfile(std::string_view text, std::string_view source) {
    const workspace::toml::Document doc = workspace::toml::parse(text, source);
    const workspace::toml::Table& root = doc.at("");
    const workspace::toml::Entry* version = root.find("version");
    if (version == nullptr || !std::holds_alternative<std::int64_t>(version->value) ||
        (std::get<std::int64_t>(version->value) != 1 &&
         std::get<std::int64_t>(version->value) != 2)) {
        fail(source, version == nullptr ? 1 : version->line, "version must be 2",
             "start the file with `version = 2`; version 1 (git and commit only) is still read "
             "and `ulsp plugin install` rewrites it; a newer ulsp writes newer versions");
    }
    // Version 1 pinned a commit and nothing to check the bytes by.
    const bool legacy = std::get<std::int64_t>(version->value) == 1;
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
            const bool known = legacy ? key == "git" || key == "commit"
                                      : std::find(keys.begin(), keys.end(), key) != keys.end();
            if (!known) {
                fail(source, entry.line,
                     std::string("unknown key '")
                         .append(key)
                         .append("' in [")
                         .append(name)
                         .append("]"),
                     legacy ? "a version 1 entry has exactly git and commit; `ulsp plugin "
                              "install` rewrites the file as version 2"
                            : "a plugin entry has exactly git, ref, commit and content");
            }
        }
        LockedPlugin plugin{.name = name.substr(table_prefix.size()),
                            .git = text_key(table, name, "git", source),
                            .ref = {},
                            .commit = text_key(table, name, "commit", source),
                            .content = {}};
        if (legacy) {
            plugin.ref = plugin.commit;
        } else {
            plugin.ref = text_key(table, name, "ref", source);
            plugin.content = text_key(table, name, "content", source);
        }
        if (!is_source_url(plugin.git)) {
            fail(source, table.find("git")->line,
                 "git = \"" + redacted_url(plugin.git) + "\" is not an https URL",
                 "pin plugins by an https:// clone URL");
        }
        if (!legacy && !is_ref_name(plugin.ref)) {
            fail(source, table.find("ref")->line,
                 "ref = \"" + plugin.ref + "\" is not a tag, branch or commit name",
                 "use letters, digits and . _ - / + only");
        }
        if (!is_commit_id(plugin.commit)) {
            fail(source, table.find("commit")->line,
                 "commit = \"" + plugin.commit + "\" is not a full lowercase commit id",
                 "write all 40 (or 64) hex digits; a tag or short hash can move");
        }
        if (!legacy &&
            (!plugin.content.starts_with(content_prefix) ||
             plugin.content.size() != content_prefix.size() + 64 ||
             !lower_hex(std::string_view(plugin.content).substr(content_prefix.size())))) {
            fail(source, table.find("content")->line,
                 "content = \"" + plugin.content + "\" is not sha256:<64 lowercase hex digits>",
                 "run `ulsp plugin install <git-url>` to write the entry; do not edit the hash");
        }
        out.plugins.push_back(std::move(plugin));
    }
    return out; // doc is a map ordered by table name, so plugins are sorted
}

std::string render_lockfile(const Lockfile& lock) {
    std::vector<const LockedPlugin*> sorted;
    sorted.reserve(lock.plugins.size());
    for (const LockedPlugin& plugin : lock.plugins) {
        sorted.push_back(&plugin);
    }
    std::sort(sorted.begin(), sorted.end(),
              [](const LockedPlugin* a, const LockedPlugin* b) { return a->name < b->name; });
    std::string out = "# Written by `ulsp plugin install`. Check it in; do not edit by hand.\n"
                      "version = 2\n";
    for (const LockedPlugin* plugin : sorted) {
        out += "\n[plugin." + plugin->name + "]\ngit = \"" + plugin->git + "\"\nref = \"" +
               plugin->ref + "\"\ncommit = \"" + plugin->commit + "\"\ncontent = \"" +
               plugin->content + "\"\n";
    }
    // The one validator: a value that would not read back is refused before it
    // reaches disk.
    (void)parse_lockfile(out, "ulsp.lock (to be written)");
    return out;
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
