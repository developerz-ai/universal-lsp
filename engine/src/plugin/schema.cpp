#include "engine/plugin/schema.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <array>
#include <tuple>

namespace ulsp::plugin {
namespace {

using enum FieldType;

constexpr std::string_view docs = "docs/plugins/schema.md";

const FieldSpec* spec_for(std::string_view path) {
    const auto rows = schema();
    const auto it = std::find_if(rows.begin(), rows.end(),
                                 [&](const FieldSpec& row) { return row.path == path; });
    return it == rows.end() ? nullptr : &*it;
}

std::string join(std::string_view parent, std::string_view key) {
    return parent.empty() ? std::string(key) : std::string(parent) + "." + std::string(key);
}

/// `path` is a direct record child of `parent`: "a.b" of "a", "a[].b" of "a[]".
bool is_child(std::string_view parent, std::string_view path) {
    if (!parent.empty()) {
        if (!path.starts_with(parent) || path.substr(parent.size()).substr(0, 1) != ".") {
            return false;
        }
        path.remove_prefix(parent.size() + 1);
    }
    return !path.empty() && path.find_first_of(".[") == std::string_view::npos;
}

std::vector<const FieldSpec*> children(std::string_view parent) {
    std::vector<const FieldSpec*> out;
    for (const FieldSpec& row : schema()) {
        if (is_child(parent, row.path)) {
            out.push_back(&row);
        }
    }
    return out;
}

std::string_view expected(const FieldSpec& spec) {
    switch (spec.type) {
    case string:
        return "a string";
    case integer:
        return "a whole number";
    case boolean:
        return "true or false";
    case function:
        return "a function";
    case list:
        return "a list";
    case record:
    case named_map:
        return "a table of named keys";
    }
    return "?";
}

std::string example(const FieldSpec& spec) {
    switch (spec.type) {
    case string:
        return "\"text\"";
    case integer:
        return "1";
    case boolean:
        return "true";
    case function:
        return "function(...) ... end";
    case list: {
        const FieldSpec* item = spec_for(std::string(spec.path) + "[]");
        return item != nullptr && item->type == record ? "{ { ... } }" : "{ \"a\", \"b\" }";
    }
    case record:
        return "{ key = value }";
    case named_map:
        return "{ method = { \"enqueue\" } }";
    }
    return "?";
}

std::string got(const Tree& node) {
    struct Name {
        std::string operator()(bool /*v*/) const { return "a boolean"; }

        std::string operator()(std::int64_t /*v*/) const { return "a whole number"; }

        std::string operator()(double /*v*/) const { return "a number with a fraction"; }

        std::string operator()(const std::string& v) const { return "the string \"" + v + "\""; }

        std::string operator()(FunctionSlot /*v*/) const { return "a function"; }

        std::string operator()(const Table& v) const {
            if (!v.keys.empty() && !v.items.empty()) {
                return "a table mixing named keys and list items";
            }
            return v.keys.empty() ? "a list" : "a table of named keys";
        }
    };

    return std::visit(Name{}, node.value);
}

class Validator {
public:
    explicit Validator(std::string_view source) : source_(source) {}

    void check_record(const Table& table, std::string_view spec_path,
                      const std::string& key) const {
        for (std::size_t i = 0; i < table.keys.size(); ++i) {
            const std::string child = join(spec_path, table.keys[i]);
            const std::string shown = join(key, table.keys[i]);
            const FieldSpec* spec = is_child(spec_path, child) ? spec_for(child) : nullptr;
            if (spec == nullptr) {
                const auto removed =
                    std::ranges::find(removed_keys(), std::string_view(child), &RemovedKey::path);
                if (removed != removed_keys().end()) {
                    fail_at(source_, shown, std::string(removed->why), std::string(removed->fix));
                }
                std::string known;
                for (const FieldSpec* row : children(spec_path)) {
                    known += (known.empty() ? "" : ", ") + std::string(last(row->path));
                }
                fail_at(source_, shown, "is not a known key",
                        "use one of: " + known + " (" + std::string(docs) + ")");
            }
            check_node(table.values[i], *spec, shown);
        }
        for (const FieldSpec& row : schema()) {
            if (row.required && is_child(spec_path, row.path) &&
                table.find(last(row.path)) == nullptr) {
                fail_at(source_, join(key, last(row.path)), "is required but missing",
                        "add it — " + std::string(row.summary) + " (" + std::string(docs) + ")");
            }
        }
    }

private:
    static std::string_view last(std::string_view path) {
        const auto dot = path.rfind('.');
        return dot == std::string_view::npos ? path : path.substr(dot + 1);
    }

    void check_node(const Tree& value, const FieldSpec& spec, const std::string& key) const {
        const auto* table = std::get_if<Table>(&value.value);
        const bool ok = [&] {
            switch (spec.type) {
            case string:
                return std::holds_alternative<std::string>(value.value);
            case integer:
                return std::holds_alternative<std::int64_t>(value.value);
            case boolean:
                return std::holds_alternative<bool>(value.value);
            case function:
                return std::holds_alternative<FunctionSlot>(value.value);
            case list:
                return table != nullptr && table->keys.empty();
            case record:
            case named_map:
                return table != nullptr && table->items.empty();
            }
            return false;
        }();
        if (!ok) {
            fail_at(source_, key, "must be " + std::string(expected(spec)) + ", got " + got(value),
                    "write " + std::string(expected(spec)) + ", e.g. " + example(spec) + " (" +
                        std::string(docs) + ")");
        }
        if (!spec.choices.empty()) {
            const auto& text = std::get<std::string>(value.value);
            if (std::find(spec.choices.begin(), spec.choices.end(), text) == spec.choices.end()) {
                std::string allowed;
                for (const std::string_view c : spec.choices) {
                    allowed += (allowed.empty() ? "" : ", ") + std::string(c);
                }
                fail_at(source_, key, "is \"" + text + "\", not a known value",
                        "use one of: " + allowed);
            }
        }
        if (spec.type == list && table != nullptr) {
            const FieldSpec* item = spec_for(std::string(spec.path) + "[]");
            for (std::size_t i = 0; i < table->items.size(); ++i) {
                check_node(table->items[i], *item, key + "[" + std::to_string(i + 1) + "]");
            }
        } else if (spec.type == named_map && table != nullptr) {
            const FieldSpec* item = spec_for(std::string(spec.path) + "[*]");
            for (std::size_t i = 0; i < table->keys.size(); ++i) {
                check_node(table->values[i], *item, join(key, table->keys[i]));
            }
        } else if (spec.type == record && table != nullptr) {
            check_record(*table, spec.path, key);
        }
    }

    std::string_view source_;
};

std::string type_text(const FieldSpec& spec) {
    if (spec.type == list) {
        const FieldSpec* item = spec_for(std::string(spec.path) + "[]");
        return "list of " + (item == nullptr ? std::string("?") : type_text(*item));
    }
    if (!spec.choices.empty()) {
        std::string out = "string: one of";
        for (const std::string_view c : spec.choices) {
            out += (c == spec.choices.front() ? " `" : ", `") + std::string(c) + "`";
        }
        return out;
    }
    switch (spec.type) {
    case string:
        return "string";
    case integer:
        return "integer";
    case boolean:
        return "boolean";
    case function:
        return "function";
    case list:
    case record:
        return "table";
    case named_map:
        return "map of " + type_text(*spec_for(std::string(spec.path) + "[*]"));
    }
    return "?";
}

/// A Markdown table padded the way the repo's formatter (biome) writes one, so
/// the generated file passes the docs format check unchanged.
std::string markdown_table(const std::vector<const FieldSpec*>& specs) {
    using Row = std::array<std::string, 5>;
    std::vector<Row> cells{{"Key", "Type", "Required", "Stability", "Meaning"}};
    for (const FieldSpec* spec : specs) {
        cells.push_back({"`" + std::string(spec->path) + "`", type_text(*spec),
                         spec->required ? "yes" : "no",
                         provisional(spec->path) == nullptr ? "stable" : "provisional",
                         std::string(spec->summary)});
    }
    std::array<std::size_t, std::tuple_size_v<Row>> width{};
    for (const auto& row : cells) {
        for (std::size_t c = 0; c < width.size(); ++c) {
            width[c] = std::max(width[c], row[c].size());
        }
    }
    const auto line = [&](const Row& row) {
        std::string out = "|";
        for (std::size_t c = 0; c < width.size(); ++c) {
            out += " " + row[c] + std::string(width[c] - row[c].size(), ' ') + " |";
        }
        return out + "\n";
    };
    std::string out = line(cells[0]);
    out += "|";
    for (const std::size_t w : width) {
        out += " " + std::string(w, '-') + " |";
    }
    out += "\n";
    for (std::size_t r = 1; r < cells.size(); ++r) {
        out += line(cells[r]);
    }
    return out;
}

} // namespace

const Tree* Table::find(std::string_view key) const noexcept {
    const auto it = std::lower_bound(keys.begin(), keys.end(), key);
    return it == keys.end() || *it != key ? nullptr
                                          : &values[static_cast<std::size_t>(it - keys.begin())];
}

const ProvisionalKey* provisional(std::string_view path) {
    const auto keys = provisional_keys();
    const auto it = std::ranges::find_if(keys, [&](const ProvisionalKey& key) {
        return path.starts_with(key.path) &&
               (path.size() == key.path.size() || path[key.path.size()] == '.' ||
                path[key.path.size()] == '[');
    });
    return it == keys.end() ? nullptr : &*it;
}

std::vector<std::string_view> provisional_in(const Table& root) {
    std::vector<std::string_view> out;
    for (const ProvisionalKey& key : provisional_keys()) {
        const Table* at = &root;
        std::string_view rest = key.path;
        for (auto dot = rest.find('.'); at != nullptr && dot != std::string_view::npos;
             dot = rest.find('.')) {
            at = table_at(*at, rest.substr(0, dot));
            rest.remove_prefix(dot + 1);
        }
        if (at != nullptr && at->find(rest) != nullptr) {
            out.push_back(key.path);
        }
    }
    return out;
}

void fail_at(std::string_view source, std::string_view key, const std::string& problem,
             const std::string& fix) {
    throw core::PluginError(std::string(source), "key '" + std::string(key) + "' " + problem, fix);
}

void validate(const Tree& root, std::string_view source) {
    const auto* table = std::get_if<Table>(&root.value);
    if (table == nullptr || !table->items.empty()) {
        throw core::PluginError(std::string(source), "plugin.lua must return a table of named keys",
                                "end plugin.lua with `return { name = ..., ... }` (" +
                                    std::string(docs) + ")");
    }
    Validator(source).check_record(*table, "", "");
}

std::string render_schema_markdown() {
    std::string out =
        "<!-- Generated from engine/src/plugin/schema.cpp. Do not edit: "
        "ULSP_REGENERATE=1 ctest --preset dev -R engine_plugin_schema_doc rewrites it. -->\n\n"
        "# Plugin manifest schema\n\n"
        "`plugin.lua` returns one table. Every key below is checked when the plugin loads: an "
        "unknown key, a wrong type or a missing required key refuses the plugin with an error "
        "naming the key and the fix. `[]` means \"each item of the list\". `[*]` means \"each "
        "value of a named map\". \"Required\" is "
        "relative to the enclosing table. How to use each tier: "
        "[authoring.md](authoring.md).\n\n"
        "A **stable** key keeps its name and meaning until the next major version of the engine. "
        "A **provisional** one may change or leave in a minor release; `ulsp plugin check` names "
        "those a plugin uses. What else a plugin can rely on: "
        "[stability.md](../engine/stability.md#plugins). Provisional:\n\n";
    for (const ProvisionalKey& key : provisional_keys()) {
        out += "- `" + std::string(key.path) + "`: " + std::string(key.why) + "\n";
    }
    out += "- the route captures (`@definition.route`, `@route.*`) in `queries.facts`: "
           "frameworks still add shapes ([authoring.md](authoring.md#routes))\n"
           "- what says the type of a variable and of a key, and what a block implements "
           "(`@binding`, `@scope.pattern`, `@reference.skip.unowned`, `reference.receiver`, "
           "`@receiver.interface`) in `queries.facts`: one language uses it so far "
           "([authoring.md](authoring.md#tier-1-queries))\n";
    out += "\n## Top level\n\n" + markdown_table(children(""));
    for (const FieldSpec* top : children("")) {
        if (top->type != list && top->type != record && top->type != named_map) {
            continue;
        }
        std::vector<const FieldSpec*> section;
        for (const FieldSpec& row : schema()) {
            const std::string_view rest =
                row.path.substr(std::min(row.path.size(), top->path.size()));
            const bool inside = row.path.starts_with(top->path) && !rest.empty() &&
                                (rest[0] == '.' || rest[0] == '[');
            // A scalar item row only repeats what its list row already says.
            if (inside && !(row.path.ends_with("[]") && row.type != record)) {
                section.push_back(&row);
            }
        }
        out += "\n## `" + std::string(top->path) + "`\n\n" + std::string(top->summary) + "\n\n" +
               markdown_table(section);
    }
    return out;
}

} // namespace ulsp::plugin
