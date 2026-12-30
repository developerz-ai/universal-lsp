#include "engine/workspace/config.hpp"

#include "engine/core/error.hpp"
#include "engine/core/units.hpp"
#include "engine/workspace/defaults.hpp"
#include "workspace/read_text.hpp"
#include "workspace/toml_lite.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <string_view>
#include <system_error>

namespace ulsp::workspace {
namespace {

namespace fs = std::filesystem;

constexpr std::string_view seam = "workspace::Config";
constexpr core::DurationRange window_range{.max = std::chrono::minutes{1}};

struct Known {
    std::string_view table;
    std::vector<std::string_view> keys; // empty: any key (the [languages] map)
};

const std::vector<Known>& schema() {
    static const std::vector<Known> known = {
        {"", {}},
        {"index", {"include", "exclude", "extensions", "rank_lower"}},
        {"languages", {}},
        {"watch", {"quiet", "max_wait"}},
        {"affected", {"outside"}},
    };
    return known;
}

class Reader {
public:
    Reader(const toml::Document& doc, std::string_view source) : doc_(doc), source_(source) {}

    [[noreturn]] void error(unsigned line, const std::string& problem,
                            const std::string& fix) const {
        throw core::ConfigError(std::string(seam),
                                std::string(source_) + ":" + std::to_string(line) + ": " + problem,
                                fix + " (schema: docs/engine/config.md)");
    }

    void check_schema() const {
        for (const auto& [name, table] : doc_) {
            if (name.starts_with("layers.")) {
                check_keys(name, table, {"paths", "may_use"});
                continue;
            }
            if (name == "layers") {
                error(table.line, "[layers] takes no keys of its own",
                      "declare each layer as its own table: [layers.<name>] with paths and "
                      "may_use");
            }
            const auto known = std::find_if(schema().begin(), schema().end(),
                                            [&](const Known& k) { return k.table == name; });
            if (known == schema().end()) {
                error(table.line, "unknown table [" + name + "]",
                      "use one of [index], [languages], [watch], [affected], [layers.<name>]");
            }
            if (name.empty() && !table.entries.empty()) {
                error(table.entries.front().second.line,
                      "key '" + table.entries.front().first + "' is outside any table",
                      "put it under [index], [languages], [watch] or [affected]");
            }
            if (!known->keys.empty()) {
                check_keys(name, table, known->keys);
            }
        }
    }

    void check_keys(const std::string& name, const toml::Table& table,
                    const std::vector<std::string_view>& keys) const {
        for (const auto& [key, entry] : table.entries) {
            if (std::find(keys.begin(), keys.end(), key) == keys.end()) {
                refuse_deprioritize(name, key, entry);
                refuse_milliseconds(name, key, entry, keys);
                std::string list;
                for (const std::string_view k : keys) {
                    list += list.empty() ? "" : ", ";
                    list += k;
                }
                std::string problem = "unknown key '";
                problem.append(name).append(".").append(key).append("'");
                std::string fix = "known keys in [";
                fix.append(name).append("]: ").append(list);
                error(entry.line, problem, fix);
            }
        }
    }

    /// `index.deprioritize`, a 0.x key nothing read.
    void refuse_deprioritize(std::string_view table, std::string_view key,
                             const toml::Entry& entry) const {
        if (table == "index" && key == "deprioritize") {
            error(entry.line, "key 'index.deprioritize' is not read any more",
                  "it had no effect: delete the line. To have files rank below the rest in "
                  "`search` and `explore`, name them in index.rank_lower");
        }
    }

    /// `watch.quiet_ms = 2500`, a 0.x key: a time takes its unit now.
    void refuse_milliseconds(const std::string& table, std::string_view key,
                             const toml::Entry& entry,
                             const std::vector<std::string_view>& keys) const {
        constexpr std::string_view suffix = "_ms";
        const auto* n = std::get_if<std::int64_t>(&entry.value);
        if (n == nullptr || !key.ends_with(suffix)) {
            return;
        }
        const auto now = key.substr(0, key.size() - suffix.size());
        if (std::find(keys.begin(), keys.end(), now) != keys.end()) {
            error(entry.line, "key '" + table + "." + std::string(key) + "' is not read any more",
                  "write " + std::string(now) + " = \"" + std::to_string(*n) + "ms\"");
        }
    }

    const toml::Entry* find(std::string_view table, std::string_view key) const {
        const auto it = doc_.find(table);
        return it == doc_.end() ? nullptr : it->second.find(key);
    }

    template <class T>
    const T* get(std::string_view table, std::string_view key) const {
        const toml::Entry* entry = find(table, key);
        return entry == nullptr ? nullptr : as<T>(table, key, *entry);
    }

    /// The value of `entry`, which is `key` of `table`: for who goes through a whole table, as
    /// `get` looks for the key from the first on.
    template <class T>
    const T* as(std::string_view table, std::string_view key, const toml::Entry& entry) const {
        const T* value = std::get_if<T>(&entry.value);
        if (value == nullptr) {
            const std::string_view want = std::is_same_v<T, std::int64_t>  ? "an integer"
                                          : std::is_same_v<T, std::string> ? "a string"
                                                                           : "an array of strings";
            error(entry.line,
                  std::string(table) + "." + std::string(key) + " is " +
                      std::string(toml::type_name(entry.value)) + ", expected " + std::string(want),
                  "write it as " + std::string(want));
        }
        return value;
    }

    /// Of a key that `get` or `find` gave. 0, no line at all, of any other.
    unsigned line(std::string_view table, std::string_view key) const {
        const toml::Entry* entry = find(table, key);
        return entry == nullptr ? 0 : entry->line;
    }

    /// `ulsp.toml:12`, for an error that only the index can tell of.
    std::string where(std::string_view table, std::string_view key) const {
        return std::string(source_) + ":" + std::to_string(line(table, key));
    }

    const toml::Document& doc() const noexcept { return doc_; }

private:
    const toml::Document& doc_;
    std::string_view source_;
};

/// The patterns of `[index] key`, each of which has to say what it covers and not what it does
/// not: `instead` is where that belongs.
std::vector<PathPattern> positive(const Reader& reader, std::string_view key,
                                  const std::string& prefix, const std::string& instead) {
    std::vector<PathPattern> out;
    const auto* list = reader.get<std::vector<std::string>>("index", key);
    if (list == nullptr) {
        return out;
    }
    for (const std::string& text : *list) {
        auto pattern = PathPattern::parse(text, prefix);
        if (!pattern || pattern->negated()) {
            reader.error(reader.line("index", key),
                         "index." + std::string(key) + " entry '" + text +
                             "' is not a positive pattern",
                         "use gitignore syntax without '!' or '#'" + instead);
        }
        out.push_back(std::move(*pattern));
    }
    return out;
}

std::chrono::milliseconds window(const Reader& reader, std::string_view key,
                                 std::chrono::milliseconds fallback) {
    const auto* entry = reader.find("watch", key);
    if (entry == nullptr) {
        return fallback;
    }
    const std::string name = "watch." + std::string(key);
    if (const auto* n = std::get_if<std::int64_t>(&entry->value)) {
        reader.error(entry->line, name + " is " + std::to_string(*n) + ", a number without a unit",
                     "write it as a string with its unit: \"" + std::to_string(*n) + "ms\"");
    }
    try {
        return core::parse_duration(*reader.get<std::string>("watch", key), name, window_range);
    } catch (const core::ConfigError& e) {
        reader.error(entry->line, e.problem(), e.fix());
    }
}

std::vector<Layer> read_layers(const Reader& reader) {
    std::vector<std::pair<unsigned, std::string>> tables; // by line: file order
    for (const auto& [name, table] : reader.doc()) {
        if (name.starts_with("layers.")) {
            tables.emplace_back(table.line, name);
        }
    }
    std::sort(tables.begin(), tables.end());
    std::vector<Layer> layers;
    for (const auto& [line, table] : tables) {
        Layer layer{table.substr(std::string_view("layers.").size()), {}, {}};
        const auto* paths = reader.get<std::vector<std::string>>(table, "paths");
        if (paths == nullptr || paths->empty()) {
            reader.error(line, table + " has no paths",
                         "add paths = [\"src/ui/\"] (gitignore patterns, workspace-relative)");
        }
        for (const std::string& text : *paths) {
            auto pattern = PathPattern::parse(text, "");
            if (!pattern || pattern->negated()) {
                reader.error(reader.line(table, "paths"),
                             std::string(table)
                                 .append(".paths entry '")
                                 .append(text)
                                 .append("' is not a positive pattern"),
                             "use gitignore syntax without '!' or '#'");
            }
            layer.paths.push_back(std::move(*pattern));
        }
        if (const auto* may_use = reader.get<std::vector<std::string>>(table, "may_use")) {
            layer.may_use = *may_use;
        }
        layers.push_back(std::move(layer));
    }
    std::set<std::string_view> names;
    for (const Layer& layer : layers) {
        names.insert(layer.name);
    }
    for (const Layer& layer : layers) {
        for (const std::string& used : layer.may_use) {
            if (!names.contains(used)) {
                const std::string table = "layers." + layer.name;
                reader.error(reader.line(table, "may_use"),
                             std::string(table)
                                 .append(".may_use names '")
                                 .append(used)
                                 .append("', which is not a declared layer"),
                             "declare [layers." + used + "] or remove it from may_use");
            }
        }
    }
    return layers;
}

std::optional<std::vector<OutsidePattern>> read_outside(const Reader& reader) {
    const auto* list = reader.get<std::vector<std::string>>("affected", "outside");
    if (list == nullptr) {
        return std::nullopt;
    }
    std::vector<OutsidePattern> out;
    for (const std::string& text : *list) {
        auto pattern = PathPattern::parse(text, "");
        if (!pattern || pattern->negated()) {
            reader.error(reader.line("affected", "outside"),
                         "affected.outside entry '" + text + "' is not a positive pattern",
                         "use gitignore syntax without '!' or '#': \"tests/e2e/\"");
        }
        out.push_back({std::move(*pattern), text, reader.where("affected", "outside")});
    }
    return out;
}

bool is_language_id(std::string_view id) {
    return !id.empty() && std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '+';
    });
}

} // namespace

Config::Config(std::string root_prefix, std::string_view gitattributes)
    : root_prefix_(std::move(root_prefix)) {
    for (const auto& [rules, lines] :
         {std::pair{&never_, never_source()}, std::pair{&tools_, tool_names()},
          std::pair{&guesses_, guessed_names()}, std::pair{&copies_, copy_names()}}) {
        for (const std::string_view line : lines) {
            std::optional<PathPattern> pattern = PathPattern::parse(line, root_prefix_);
            if (!pattern) {
                throw core::InvariantError("workspace::Config",
                                           "'" + std::string(line) + "' parses to no pattern",
                                           "fix the line in engine/src/workspace/defaults.cpp");
            }
            rules->add(*std::move(pattern));
        }
    }
    for (std::string& line : gitattributes_excludes(gitattributes)) {
        if (auto pattern = PathPattern::parse(line, root_prefix_)) {
            declared_.push_back({*std::move(pattern), std::move(line)});
        }
    }
}

Config Config::parse(std::string_view toml_text, std::string_view source, std::string root_prefix,
                     std::string_view gitattributes) {
    const toml::Document doc = toml::parse(toml_text, source);
    const Reader reader(doc, source);
    reader.check_schema();

    Config config(std::move(root_prefix), gitattributes);
    const std::string& prefix = config.root_prefix_;
    if (const auto* excludes = reader.get<std::vector<std::string>>("index", "exclude")) {
        for (const std::string& text : *excludes) {
            auto pattern = PathPattern::parse(text, prefix);
            if (!pattern) {
                reader.error(reader.line("index", "exclude"),
                             "index.exclude entry '" + text + "' is empty or a comment",
                             "remove it, or write a gitignore pattern");
            }
            config.exclude_.add(std::move(*pattern));
        }
    }
    config.include_ = positive(reader, "include", prefix, "; negation belongs in index.exclude");
    config.rank_lower_ = positive(reader, "rank_lower", "", "");
    if (const auto* extensions = reader.get<std::vector<std::string>>("index", "extensions")) {
        for (const std::string& ext : *extensions) {
            if (ext.size() < 2 || ext.front() != '.' || ext.find('/') != std::string::npos) {
                reader.error(reader.line("index", "extensions"),
                             "index.extensions entry '" + ext + "' is not an extension",
                             "write extensions with their dot: \".rs\", \".d.ts\"");
            }
            config.extensions_.push_back(ext);
        }
    }
    if (const auto it = doc.find("languages"); it != doc.end()) {
        for (const auto& [glob, entry] : it->second.entries) {
            const auto* id = reader.as<std::string>("languages", glob, entry);
            auto pattern = PathPattern::parse(glob, prefix);
            if (!pattern || pattern->negated()) {
                reader.error(entry.line, "languages key '" + glob + "' is not a positive pattern",
                             "quote a gitignore pattern: \"*.h\" = \"cpp\"");
            }
            if (!is_language_id(*id)) {
                reader.error(entry.line,
                             "languages.\"" + glob + "\" = \"" + *id + "\" is not a language id",
                             "use a lowercase plugin id such as \"cpp\" or \"typescript\"");
            }
            config.languages_.emplace_back(std::move(*pattern), *id);
        }
    }
    config.layers_ = read_layers(reader);
    config.outside_ = read_outside(reader);
    config.debounce_.max_wait = window(reader, "max_wait", config.debounce_.max_wait);
    // A file that only caps the wait asks for nothing about the quiet period: its
    // default gives way instead of making the file an error.
    config.debounce_.quiet =
        window(reader, "quiet", std::min(config.debounce_.quiet, config.debounce_.max_wait));
    if (config.debounce_.max_wait < config.debounce_.quiet) {
        reader.error(reader.find("watch", "max_wait") != nullptr ? reader.line("watch", "max_wait")
                                                                 : reader.line("watch", "quiet"),
                     "watch.max_wait (" + core::duration_text(config.debounce_.max_wait) +
                         ") is below watch.quiet (" + core::duration_text(config.debounce_.quiet) +
                         ")",
                     "max_wait bounds the whole burst, so it must be >= quiet");
    }
    return config;
}

ConfigText ConfigText::read(const fs::path& workspace_root) {
    const fs::path gitattributes = workspace_root / ".gitattributes";
    std::error_code ec;
    const bool linked = fs::is_symlink(fs::symlink_status(gitattributes, ec)); // git reads none
    return {read_own_config(workspace_root, "ulsp.toml"),
            read_own_config(workspace_root, fs::path(".ulsp") / "config.toml"),
            linked ? std::string() : read_config_if_exists(gitattributes).value_or("")};
}

Config Config::load(const fs::path& workspace_root, std::string root_prefix) {
    return of(ConfigText::read(workspace_root), workspace_root, std::move(root_prefix));
}

Config Config::of(const ConfigText& text, const fs::path& workspace_root, std::string root_prefix) {
    const fs::path top = workspace_root / "ulsp.toml";
    const fs::path local = workspace_root / ".ulsp" / "config.toml";
    if (text.top && text.local) {
        throw core::ConfigError(std::string(seam),
                                "both '" + top.string() + "' and '" + local.string() + "' exist",
                                "keep one: ulsp.toml (committed) or .ulsp/config.toml (local)");
    }
    if (text.top) {
        return parse(*text.top, top.string(), std::move(root_prefix), text.attributes);
    }
    if (text.local) {
        return parse(*text.local, local.string(), std::move(root_prefix), text.attributes);
    }
    return Config(std::move(root_prefix), text.attributes);
}

bool Config::wants_file(std::string_view path) const {
    if (!include_.empty() && std::none_of(include_.begin(), include_.end(),
                                          [&](const PathPattern& p) { return p.covers(path); })) {
        return false;
    }
    if (extensions_.empty()) {
        return true;
    }
    const std::string_view name = path.substr(path.rfind('/') + 1);
    return std::any_of(extensions_.begin(), extensions_.end(),
                       [&](const std::string& ext) { return name.ends_with(ext); });
}

const Layer* Config::layer_of(std::string_view path) const {
    for (const Layer& layer : layers_) {
        if (std::any_of(layer.paths.begin(), layer.paths.end(),
                        [&](const PathPattern& p) { return p.covers(path); })) {
            return &layer;
        }
    }
    return nullptr;
}

bool Config::ranks_lower(std::string_view path) const {
    return std::ranges::any_of(rank_lower_, [&](const PathPattern& p) { return p.covers(path); });
}

std::string_view Config::language(std::string_view path) const {
    for (auto it = languages_.rbegin(); it != languages_.rend(); ++it) {
        if (it->first.covers(path)) {
            return it->second;
        }
    }
    return {};
}

} // namespace ulsp::workspace
