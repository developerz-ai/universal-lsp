#include "engine/plugin/manifest.hpp"

#include "engine/core/error.hpp"
#include "engine/plugin/content_markers.hpp"
#include "engine/plugin/lua_state.hpp"
#include "engine/version.h"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <charconv>
#include <initializer_list>

namespace ulsp::plugin {
namespace {

bool lower_alnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

bool digit(char c) {
    return c >= '0' && c <= '9';
}

/// `[a-z][a-z0-9<extra>]*`
bool identifier(std::string_view s, std::string_view extra) {
    return !s.empty() && s[0] >= 'a' && s[0] <= 'z' && std::all_of(s.begin(), s.end(), [&](char c) {
        return lower_alnum(c) || extra.find(c) != std::string_view::npos;
    });
}

/// An integer the schema marks required: validation already rejected its absence.
std::int64_t required_integer(const Table& table, std::string_view key) {
    const std::optional<std::int64_t> v = integer_at(table, key);
    if (!v.has_value()) {
        throw core::InvariantError("plugin::manifest",
                                   "required key '" + std::string(key) + "' is absent",
                                   "the schema row for this key must say required");
    }
    return *v;
}

std::optional<std::uint32_t> number(std::string_view s) {
    std::uint32_t out = 0;
    const auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    if (ec != std::errc{} || end != s.data() + s.size() || s.empty()) {
        return std::nullopt;
    }
    return out;
}

bool semver(std::string_view v) {
    const auto dash = v.find('-');
    const std::string_view core = v.substr(0, dash);
    int dots = 0;
    for (const char c : core) {
        dots += c == '.' ? 1 : 0;
        if (!digit(c) && c != '.') {
            return false;
        }
    }
    return dots == 2 && !core.starts_with('.') && !core.ends_with('.') &&
           core.find("..") == std::string_view::npos &&
           (dash == std::string_view::npos || dash + 1 < v.size());
}

/// Relative, inside the plugin dir: no absolute path, no `..`, no backslash.
bool contained(std::string_view path) {
    if (path.empty() || path[0] == '/' || path.find('\\') != std::string_view::npos ||
        path.find(':') != std::string_view::npos) {
        return false;
    }
    std::size_t start = 0;
    while (start <= path.size()) {
        const auto end = std::min(path.find('/', start), path.size());
        const std::string_view seg = path.substr(start, end - start);
        if (seg.empty() || seg == "..") {
            return false;
        }
        start = end + 1;
    }
    return true;
}

std::string item(std::string_view list, std::size_t i) {
    return std::string(list) + "[" + std::to_string(i + 1) + "]";
}

void read_engine(const Table& root, std::string_view source, Manifest& out) {
    const std::string& engine = *string_at(root, "engine");
    const std::string_view rest = std::string_view(engine).substr(engine.starts_with(">=") ? 2 : 0);
    const auto dot = rest.find('.');
    const auto major = number(rest.substr(0, dot));
    const auto minor = dot == std::string_view::npos ? std::nullopt : number(rest.substr(dot + 1));
    if (!engine.starts_with(">=") || !major.has_value() || !minor.has_value()) {
        fail_at(source, "engine", "is \"" + engine + "\", not a minimum version",
                "write engine = \">=MAJOR.MINOR\", e.g. \">=0.0\"");
    }
    out.engine_major = major.value();
    out.engine_minor = minor.value();
    if (out.engine_major > ULSP_VERSION_MAJOR ||
        (out.engine_major == ULSP_VERSION_MAJOR && out.engine_minor > ULSP_VERSION_MINOR)) {
        fail_at(source, "engine",
                "asks for " + engine + ", but this engine is " + ULSP_VERSION_STRING,
                "upgrade ulsp, or pin an older version of this plugin");
    }
}

LanguageSpec read_language(const Table& table, std::string_view source, const std::string& key) {
    LanguageSpec lang{.id = *string_at(table, "id"),
                      .extensions = strings_at(table, "extensions"),
                      .shared_extensions = strings_at(table, "shared_extensions"),
                      .content_markers = strings_at(table, "content_markers"),
                      .filenames = strings_at(table, "filenames"),
                      .shebangs = strings_at(table, "shebangs"),
                      .aliases = strings_at(table, "aliases")};
    if (!identifier(lang.id, "_-+.")) {
        fail_at(source, key + ".id", "is \"" + lang.id + "\", not a language id",
                "use lowercase letters, digits, '_', '-', '+', '.', starting with a letter");
    }
    if (lang.extensions.empty() && lang.filenames.empty() && lang.shebangs.empty()) {
        fail_at(source, key, "matches no file",
                "give it extensions, filenames or shebangs (or several)");
    }
    for (const auto& [field, list] : {std::pair{".extensions", &lang.extensions},
                                      std::pair{".shared_extensions", &lang.shared_extensions}}) {
        for (std::size_t i = 0; i < list->size(); ++i) {
            const std::string& ext = (*list)[i];
            if (ext.size() < 2 || ext[0] != '.' || ext.find_first_of("/\\") != std::string::npos) {
                fail_at(source, item(key + field, i), "is \"" + ext + "\", not an extension",
                        "write it with the leading dot, e.g. \".lua\"");
            }
        }
    }
    for (std::size_t i = 0; i < lang.shared_extensions.size(); ++i) {
        if (std::ranges::find(lang.extensions, lang.shared_extensions[i]) !=
            lang.extensions.end()) {
            fail_at(source, item(key + ".shared_extensions", i),
                    "is \"" + lang.shared_extensions[i] + "\", listed in extensions too",
                    "keep it in extensions if every such file is " + lang.id +
                        ", else in shared_extensions");
        }
    }
    for (std::size_t i = 0; i < lang.content_markers.size(); ++i) {
        if (const auto wrong = ContentMarkers::problem(lang.content_markers[i]); !wrong.empty()) {
            fail_at(source, item(key + ".content_markers", i),
                    "\"" + lang.content_markers[i] + "\" " + std::string(wrong),
                    "write two or more tokens with one space between them, the first a word, "
                    "e.g. \"class * {\"");
        }
    }
    if (lang.shared_extensions.empty() != lang.content_markers.empty()) {
        fail_at(source,
                key + (lang.shared_extensions.empty() ? ".content_markers" : ".shared_extensions"),
                lang.shared_extensions.empty() ? "is given without shared_extensions"
                                               : "is given without content_markers",
                "shared_extensions names the files, content_markers says which of them are " +
                    lang.id);
    }
    for (std::size_t i = 0; i < lang.filenames.size(); ++i) {
        const std::string& name = lang.filenames[i];
        if (name.empty() || name.find_first_of("/\\") != std::string::npos) {
            fail_at(source, item(key + ".filenames", i), "is \"" + name + "\", not a file name",
                    "write a bare file name such as \"Makefile\", no directory");
        }
    }
    for (std::size_t i = 0; i < lang.shebangs.size(); ++i) {
        const std::string& name = lang.shebangs[i];
        if (name.empty() || name.find_first_of("/\\ \t") != std::string::npos) {
            fail_at(source, item(key + ".shebangs", i),
                    "is \"" + name + "\", not an interpreter name",
                    "write the bare interpreter, e.g. \"lua\" for #!/usr/bin/env lua5.4");
        }
    }
    for (std::size_t i = 0; i < lang.aliases.size(); ++i) {
        if (!identifier(lang.aliases[i], "_-+.")) {
            fail_at(source, item(key + ".aliases", i),
                    "is \"" + lang.aliases[i] + "\", not a language name",
                    "use lowercase letters, digits, '_', '-', '+', '.', starting with a letter");
        }
    }
    return lang;
}

GrammarRef read_grammar(const Table& root, std::string_view source, const LoadOptions& options) {
    const Table& g = *table_at(root, "grammar");
    const std::string* official = string_at(g, "official");
    const std::string* path = string_at(g, "path");
    if ((official == nullptr) == (path == nullptr)) {
        fail_at(source, "grammar", "must name exactly one of official or path",
                "write grammar = { official = \"<id>\" } for a grammar the engine ships");
    }
    if (official != nullptr) {
        for (const std::string_view extra : {"symbol", "abi"}) {
            if (g.find(extra) != nullptr) {
                fail_at(source, "grammar." + std::string(extra), "is only read with grammar.path",
                        "remove it; an official grammar's entry point is known");
            }
        }
        const auto& known = options.official_grammars;
        if (std::find(known.begin(), known.end(), *official) == known.end()) {
            std::string list;
            for (const std::string& id : known) {
                list += (list.empty() ? "" : ", ") + id;
            }
            fail_at(source, "grammar.official",
                    "names \"" + *official + "\", which this engine does not ship",
                    "use one of: " + (list.empty() ? std::string("(none)") : list));
        }
        return OfficialGrammar{*official};
    }
    const std::string* symbol = string_at(g, "symbol");
    const Table* abi = table_at(g, "abi");
    if (!contained(*path) ||
        !(path->ends_with(".so") || path->ends_with(".dylib") || path->ends_with(".dll"))) {
        fail_at(source, "grammar.path", "is \"" + *path + "\", not a library inside the plugin dir",
                "give a relative path ending in .so, .dylib or .dll, without '..'");
    }
    if (symbol == nullptr || !symbol->starts_with("tree_sitter_") ||
        !identifier(symbol->substr(std::string_view("tree_sitter_").size()), "_")) {
        fail_at(source, "grammar.symbol", "must name the entry point, tree_sitter_<name>",
                "add symbol = \"tree_sitter_<name>\" as the grammar's parser.c exports it");
    }
    if (abi == nullptr) {
        fail_at(source, "grammar.abi", "is required with grammar.path",
                "add abi = { min = 14, max = 15 } for the ABI the library was generated with");
    }
    const std::int64_t lo = required_integer(*abi, "min");
    const std::int64_t hi = required_integer(*abi, "max");
    if (lo < 1 || hi < lo || hi > 1000) {
        fail_at(source, "grammar.abi",
                "is " + std::to_string(lo) + ".." + std::to_string(hi) + ", not an ABI range",
                "write min <= max, e.g. { min = 14, max = 15 }");
    }
    return CommunityGrammar{.path = *path,
                            .symbol = *symbol,
                            .abi_min = static_cast<std::uint32_t>(lo),
                            .abi_max = static_cast<std::uint32_t>(hi)};
}

std::string read_query(const std::string& value, std::string_view source, const std::string& key,
                       const FileReader& files) {
    if (value.ends_with(".scm")) {
        if (!contained(value)) {
            fail_at(source, key, "is \"" + value + "\", outside the plugin dir",
                    "give a path relative to the plugin dir, without '..'");
        }
        auto text = files(value);
        if (!text.has_value()) {
            fail_at(source, key, "names \"" + value + "\", which does not exist",
                    "add the file under the plugin dir or fix the path");
        }
        return std::move(text).value();
    }
    if (value.find('(') == std::string::npos && value.find('@') == std::string::npos) {
        fail_at(source, key, "is neither a .scm file path nor query text",
                "name a file ending in .scm, or write the query inline, e.g. \"(identifier) @x\"");
    }
    return value;
}

} // namespace

Manifest read_manifest(const Table& root, std::string_view source, const FileReader& files,
                       const LoadOptions& options) {
    Manifest out;
    out.name = *string_at(root, "name");
    if (!identifier(out.name, "_-") || out.name.size() > 64) {
        fail_at(source, "name", "is \"" + out.name + "\", not a plugin name",
                "use 1-64 lowercase letters, digits, '-' or '_', starting with a letter");
    }
    out.version = *string_at(root, "version");
    if (!semver(out.version)) {
        fail_at(source, "version", "is \"" + out.version + "\", not MAJOR.MINOR.PATCH",
                "write e.g. version = \"0.1.0\"");
    }
    if (const std::string* d = string_at(root, "description")) {
        out.description = *d;
    }
    read_engine(root, source, out);

    const auto languages = tables_at(root, "languages");
    if (languages.empty()) {
        fail_at(source, "languages", "is empty", "declare at least one language");
    }
    for (std::size_t i = 0; i < languages.size(); ++i) {
        LanguageSpec lang = read_language(*languages[i], source, item("languages", i));
        for (const LanguageSpec& seen : out.languages) {
            if (seen.id == lang.id) {
                fail_at(source, item("languages", i) + ".id",
                        "repeats language \"" + lang.id + "\"", "declare each language once");
            }
        }
        out.languages.push_back(std::move(lang));
    }

    out.grammar = read_grammar(root, source, options);

    if (const Table* queries = table_at(root, "queries")) {
        for (std::size_t k = 0; k < query_kind_names.size(); ++k) {
            if (const std::string* value = string_at(*queries, query_kind_names[k])) {
                out.queries[k] = read_query(*value, source,
                                            "queries." + std::string(query_kind_names[k]), files);
            }
        }
    }
    return out;
}

Plugin load_plugin(std::string origin, const FileReader& files, const LoadOptions& options) {
    auto text = files("plugin.lua");
    if (!text.has_value()) {
        throw core::PluginError(
            origin, "there is no plugin.lua in this plugin dir",
            "a plugin dir holds plugin.lua at its root (docs/plugins/authoring.md)");
    }
    const std::string source = origin + "/plugin.lua";
    LuaState scratch(options.budget);
    Chunk chunk = scratch.load(*text, source);
    validate(chunk.root, source);
    const Table& root = std::get<Table>(chunk.root.value);
    Plugin plugin{.origin = std::move(origin),
                  .source = std::move(text).value(),
                  .manifest = read_manifest(root, source, files, options),
                  .rules = compile_rules(root, source),
                  .callbacks = std::move(chunk.callbacks)};
    if (const auto* community = std::get_if<CommunityGrammar>(&plugin.manifest.grammar)) {
        open_community_grammar(*community, source);
    }
    return plugin;
}

Plugin load_plugin_dir(const std::filesystem::path& dir, const LoadOptions& options) {
    const FileReader files = [&dir](std::string_view relative) {
        return workspace::read_text_if_exists(dir / std::filesystem::path(relative));
    };
    return load_plugin(dir.generic_string(), files, options);
}

void open_community_grammar(const CommunityGrammar& grammar, std::string_view source) {
    throw core::PluginError(
        std::string(source),
        "grammar.path \"" + grammar.path +
            "\" asks for a community grammar library, which this engine cannot load yet",
        "use grammar = { official = \"<id>\" } for now; loading plugin-built grammars is "
        "planned (docs/plugins/authoring.md, \"Bringing your own grammar\")");
}

} // namespace ulsp::plugin
