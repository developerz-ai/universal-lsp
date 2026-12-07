// Typed readers over a plugin.lua table that schema.cpp already validated. A
// type mismatch here is a bug in the schema table, so each throws
// `InvariantError`, never `PluginError`.
#include "engine/core/error.hpp"
#include "engine/plugin/schema.hpp"

namespace ulsp::plugin {

const Table* table_at(const Table& table, std::string_view key) {
    const Tree* v = table.find(key);
    if (v == nullptr) {
        return nullptr;
    }
    const auto* t = std::get_if<Table>(&v->value);
    if (t == nullptr) {
        throw core::InvariantError("plugin::table_at", "key '" + std::string(key) + "' is no table",
                                   "the schema row for this key must say list or record");
    }
    return t;
}

const std::string* string_at(const Table& table, std::string_view key) {
    const Tree* v = table.find(key);
    if (v == nullptr) {
        return nullptr;
    }
    const auto* s = std::get_if<std::string>(&v->value);
    if (s == nullptr) {
        throw core::InvariantError("plugin::string_at",
                                   "key '" + std::string(key) + "' is no string",
                                   "the schema row for this key must say string");
    }
    return s;
}

std::optional<std::int64_t> integer_at(const Table& table, std::string_view key) {
    const Tree* v = table.find(key);
    if (v == nullptr) {
        return std::nullopt;
    }
    const auto* i = std::get_if<std::int64_t>(&v->value);
    if (i == nullptr) {
        throw core::InvariantError("plugin::integer_at",
                                   "key '" + std::string(key) + "' is no integer",
                                   "the schema row for this key must say integer");
    }
    return *i;
}

std::optional<FunctionSlot> function_at(const Table& table, std::string_view key) {
    const Tree* v = table.find(key);
    if (v == nullptr) {
        return std::nullopt;
    }
    const auto* f = std::get_if<FunctionSlot>(&v->value);
    if (f == nullptr) {
        throw core::InvariantError("plugin::function_at",
                                   "key '" + std::string(key) + "' is no function",
                                   "the schema row for this key must say function");
    }
    return *f;
}

std::vector<std::string> strings_at(const Table& table, std::string_view key) {
    std::vector<std::string> out;
    if (const Table* list = table_at(table, key)) {
        for (const Tree& item : list->items) {
            out.push_back(std::get<std::string>(item.value));
        }
    }
    return out;
}

std::vector<const Table*> tables_at(const Table& table, std::string_view key) {
    std::vector<const Table*> out;
    if (const Table* list = table_at(table, key)) {
        for (const Tree& item : list->items) {
            out.push_back(&std::get<Table>(item.value));
        }
    }
    return out;
}

} // namespace ulsp::plugin
