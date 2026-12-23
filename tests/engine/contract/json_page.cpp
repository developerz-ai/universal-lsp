#include "json_page.hpp"

#include "engine/core/stdio.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <sstream>

namespace ulsp::test {
namespace {

std::string trimmed(std::string_view s) {
    const auto first = s.find_first_not_of(" \t\r");
    return first == std::string_view::npos
               ? ""
               : std::string(s.substr(first, s.find_last_not_of(" \t\r") - first + 1));
}

/// The words in backticks.
std::vector<std::string> ticked(std::string_view line) {
    std::vector<std::string> out;
    for (auto open = line.find('`'); open != std::string_view::npos;) {
        const auto close = line.find('`', open + 1);
        if (close == std::string_view::npos) {
            break;
        }
        out.emplace_back(line.substr(open + 1, close - open - 1));
        open = line.find('`', close + 1);
    }
    return out;
}

/// `hits[].name` as its steps: "hits", "[]", "name".
std::vector<std::string> steps(std::string_view path) {
    std::vector<std::string> out;
    std::string word;
    const auto flush = [&] {
        if (!word.empty()) {
            out.push_back(word);
            word.clear();
        }
    };
    for (std::size_t i = 0; i < path.size(); ++i) {
        if (path[i] == '.') {
            flush();
        } else if (path.substr(i, 2) == "[]") {
            flush();
            out.emplace_back("[]");
            ++i;
        } else {
            word += path[i];
        }
    }
    flush();
    return out;
}

std::string type_of(const rpc::JsonValue& v) {
    if (v.is_string()) {
        return "string";
    }
    if (v.is_array()) {
        return "array";
    }
    if (v.is_object()) {
        return "object";
    }
    if (yyjson_is_bool(v.raw())) {
        return "boolean";
    }
    if (yyjson_is_int(v.raw())) {
        return "integer";
    }
    return yyjson_is_real(v.raw()) ? "number" : "null";
}

/// One row into the tree under `root`. A step on the way that has no row of its own is
/// the array or the object its children make it.
void add_row(Field& root, const std::string& path, std::string type) {
    Field* at = &root;
    const auto way = steps(path);
    for (std::size_t i = 0; i < way.size(); ++i) {
        if (at->type.empty()) {
            at->type = way[i] == "[]" ? "array" : "object";
        }
        at = &at->fields[way[i]];
    }
    at->optional = type.ends_with('?');
    if (at->optional) {
        type.pop_back();
    }
    at->type = std::move(type);
}

/// Each use of a shape by name becomes the shape's own tree.
void expand(Field& field, const std::map<std::string, Field>& shapes) {
    if (const auto shape = shapes.find(field.type); shape != shapes.end()) {
        field.shape = shape->first;
        field.type = shape->second.type;
        field.fields.insert(shape->second.fields.begin(), shape->second.fields.end());
    }
    for (auto& [name, child] : field.fields) {
        expand(child, shapes);
    }
}

struct Reader {
    bool whole;
    std::vector<std::string> wrong = {};

    void read(Field& field, const rpc::JsonValue& v, const std::string& path) {
        field.seen = true;
        const std::string type = type_of(v);
        // A measured number may be a whole one.
        if (type != field.type && !(field.type == "number" && type == "integer")) {
            wrong.push_back("`" + path + "` is " + type + ", documented as " + field.type);
            return;
        }
        if (v.is_array()) {
            const auto items = v.elements();
            for (const auto& item : items) {
                read(field.fields["[]"], item, path + "[]");
            }
        } else if (v.is_object()) {
            object(field, v, path);
        }
    }

    void object(Field& field, const rpc::JsonValue& v, const std::string& path) {
        const auto any_key = std::ranges::find_if(
            field.fields, [](const auto& entry) { return entry.first.starts_with('<'); });
        yyjson_obj_iter iter = yyjson_obj_iter_with(v.raw());
        for (yyjson_val* key = nullptr; (key = yyjson_obj_iter_next(&iter)) != nullptr;) {
            const std::string name(yyjson_get_str(key), yyjson_get_len(key));
            const std::string child = path.empty() ? name : path + "." + name;
            const auto documented = field.fields.find(name);
            if (documented != field.fields.end()) {
                read(documented->second, v.field(name), child);
            } else if (any_key != field.fields.end()) {
                read(any_key->second, v.field(name), path + "." + any_key->first);
            } else {
                wrong.push_back("new field, add its row: | `" + child + "` | " +
                                type_of(v.field(name)) + " | |");
            }
        }
        for (const auto& [name, child] : field.fields) {
            if (whole && !child.optional && !name.starts_with('<') && !v.field(name).present()) {
                wrong.push_back("`" + (path.empty() ? name : path + "." + name) + "` is gone");
            }
        }
    }
};

/// Whether each field below `field` was seen, by its place. What a shape has is the shape's,
/// whichever command showed it.
void tally(const Field& field, const std::string& path, std::map<std::string, bool>& seen) {
    for (const auto& [name, child] : field.fields) {
        const std::string at =
            name == "[]" ? path + "[]" : path + (path.ends_with(' ') ? "" : ".") + name;
        seen[at] = seen[at] || child.seen;
        if (child.seen) {
            tally(child, child.shape.empty() ? at : "shape " + child.shape + ": ", seen);
        }
    }
}

} // namespace

JsonPage::JsonPage(const std::filesystem::path& file) {
    std::map<std::string, Field> shapes;
    const auto text = core::read_file(file);
    if (!text) {
        ADD_FAILURE() << "cannot read " << file;
        return;
    }
    std::istringstream in(*text);
    std::vector<Field*> into; // what the rows of the table at hand describe
    bool in_shapes = false;
    for (std::string line; std::getline(in, line);) {
        if (line.starts_with("## ")) {
            in_shapes = line.starts_with("## Shapes");
            into.clear();
            for (const auto& command : in_shapes ? std::vector<std::string>{} : ticked(line)) {
                Field& root = commands_[command];
                root.type = "object";
                into.push_back(&root);
            }
        } else if (line.starts_with("### ") && in_shapes) {
            Field& shape = shapes[trimmed(std::string_view(line).substr(4))];
            shape.type = "object";
            into = {&shape};
        } else if (line.starts_with("| `") && !into.empty()) {
            std::vector<std::string> cells;
            std::istringstream row(line.substr(1));
            for (std::string cell; std::getline(row, cell, '|');) {
                cells.push_back(trimmed(cell));
            }
            if (cells.size() < 3 || cells[1].empty() || cells[2].empty()) {
                ADD_FAILURE() << file << ": a row is | field | type | meaning |: " << line;
                continue;
            }
            std::string type = cells[1];
            if (type.starts_with('[')) { // a link to a shape: [symbol](#symbol)?
                type = type.substr(1, type.find(']') - 1) + (type.ends_with('?') ? "?" : "");
            }
            for (const auto& path : ticked(cells[0])) {
                for (Field* root : into) {
                    add_row(*root, path, type);
                }
            }
        }
    }
    for (int depth = 0; depth < 2; ++depth) { // a shape may use another
        for (auto& [name, shape] : shapes) {
            expand(shape, shapes);
        }
    }
    for (auto& [name, root] : commands_) {
        expand(root, shapes);
    }
}

std::vector<std::string> JsonPage::disagreements(const std::string& command,
                                                 const rpc::JsonValue& data, bool whole) {
    const auto root = commands_.find(command);
    if (root == commands_.end()) {
        return {"no section `" + command + "`"};
    }
    Reader reader{whole};
    reader.read(root->second, data, "");
    std::ranges::sort(reader.wrong);
    const auto twice = std::ranges::unique(reader.wrong);
    reader.wrong.erase(twice.begin(), twice.end());
    return reader.wrong;
}

std::vector<std::string> JsonPage::unseen() const {
    std::map<std::string, bool> seen;
    for (const auto& [command, root] : commands_) {
        tally(root, command + ": ", seen);
    }
    std::vector<std::string> out;
    for (const auto& [field, shown] : seen) {
        if (!shown) {
            out.push_back(field);
        }
    }
    return out;
}

} // namespace ulsp::test
