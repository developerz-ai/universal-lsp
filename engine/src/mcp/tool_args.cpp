#include "engine/mcp/tool_args.hpp"

#include "engine/core/nearest.hpp"
#include "engine/core/utf8.hpp"

#include <algorithm>
#include <charconv>
#include <set>
#include <span>
#include <system_error>
#include <utility>

namespace ulsp::mcp {
namespace {

using Type = Argument::Type;

std::string joined(const std::vector<std::string>& words) {
    std::string out;
    for (const auto& w : words) {
        out += (out.empty() ? "" : ", ") + w;
    }
    return out;
}

/// What the caller wrote, short enough for a message.
std::string shown(std::string_view text) {
    const auto start = core::utf8::head(text, 80);
    return std::string(start) + (start.size() == text.size() ? "" : "...");
}

/// JSON Schema counts a string's characters, not its bytes.
std::size_t characters(std::string_view utf8) {
    return static_cast<std::size_t>(std::ranges::count_if(
        utf8, [](char c) { return (static_cast<unsigned char>(c) & 0xC0U) != 0x80U; }));
}

std::string did_you_mean(std::string_view word, const std::vector<std::string>& known) {
    const std::vector<std::string_view> words(known.begin(), known.end());
    const auto close = core::nearest(word, words);
    return close ? "; did you mean " + std::string(*close) + "?" : "";
}

/// Checks the calls to one tool.
struct Check {
    const std::string& tool;

    [[noreturn]] void fail(std::string problem, std::string fix) const {
        throw BadArgument(tool, std::move(problem), std::move(fix));
    }

    void wrong_type(const std::string& name, std::string_view expected, const rpc::JsonValue& got,
                    std::string fix) const {
        fail("'" + name + "' must be " + std::string(expected) + ", got " +
                 std::string(got.type_name()),
             std::move(fix));
    }

    void text(const Argument& a, const std::string& name, const rpc::JsonValue& v) const {
        if (!v.is_string()) {
            wrong_type(name, "a string", v, "pass a string");
        }
        const std::string_view s = v.as_string();
        if (s.size() > a.max_length && characters(s) > a.max_length) {
            fail("'" + name + "' has " + std::to_string(characters(s)) +
                     " characters; the limit is " + std::to_string(a.max_length),
                 "shorten it");
        }
        if (!a.choices.empty() && std::ranges::find(a.choices, s) == a.choices.end()) {
            fail("'" + name + "' is \"" + shown(s) + "\", which is no " + a.name +
                     did_you_mean(s, a.choices),
                 "use one of: " + joined(a.choices));
        }
        if (a.required && s.empty()) {
            fail("'" + name + "' is empty", "pass a non-empty string as " + name);
        }
    }

    void integer(const Argument& a, const std::string& name, const rpc::JsonValue& v) const {
        const std::string fix = "pass an integer from " + std::to_string(a.min) +
                                (a.max == INT64_MAX ? " up" : " to " + std::to_string(a.max));
        if (!yyjson_is_int(v.raw())) {
            wrong_type(name, "an integer", v, fix);
        }
        const bool huge = yyjson_is_uint(v.raw()) && yyjson_get_uint(v.raw()) > INT64_MAX;
        const std::int64_t n = huge ? INT64_MAX : yyjson_get_sint(v.raw());
        if (huge || n < a.min || n > a.max) {
            fail("'" + name + "' is " +
                     (huge ? std::to_string(yyjson_get_uint(v.raw())) : std::to_string(n)) +
                     ", outside " + std::to_string(a.min) + ".." +
                     (a.max == INT64_MAX ? "" : std::to_string(a.max)),
                 fix);
        }
    }

    void list(const Argument& a, const std::string& name, const rpc::JsonValue& v) const {
        if (v.is_string()) {
            text(a, name, v);
            return;
        }
        if (!v.is_array()) {
            wrong_type(name, "an array of strings", v, "pass [\"...\", ...]");
        }
        const auto items = v.elements();
        if (items.size() > a.max_items) {
            fail("'" + name + "' has " + std::to_string(items.size()) + " items; the limit is " +
                     std::to_string(a.max_items),
                 "split the call");
        }
        for (std::size_t i = 0; i < items.size(); ++i) {
            text(a, name + "[" + std::to_string(i) + "]", items[i]);
        }
    }

    void value(const Argument& a, const std::string& name, const rpc::JsonValue& v) const {
        switch (a.type) {
        case Type::text:
            return text(a, name, v);
        case Type::integer:
            return integer(a, name, v);
        case Type::flag:
            if (!yyjson_is_bool(v.raw())) {
                wrong_type(name, "true or false", v, "pass a JSON boolean");
            }
            return;
        case Type::list:
            return list(a, name, v);
        case Type::object:
            if (!v.is_object()) {
                wrong_type(name, "an object", v, "pass an object");
            }
            return object(a.fields, name + ".", v);
        }
    }

    /// `prefix`: "" for the call itself, "rules." inside the object `rules`.
    void object(const Arguments& declared, const std::string& prefix,
                const rpc::JsonValue& v) const {
        if (v.present()) {
            yyjson_obj_iter iter = yyjson_obj_iter_with(v.raw());
            for (yyjson_val* key = nullptr; (key = yyjson_obj_iter_next(&iter)) != nullptr;) {
                const std::string_view name(yyjson_get_str(key), yyjson_get_len(key));
                if (std::ranges::find(declared, name, &Argument::name) == declared.end()) {
                    unknown(declared, prefix, name);
                }
            }
        }
        for (const Argument& a : declared) {
            const rpc::JsonValue given = v.present() ? v.field(a.name) : rpc::JsonValue{};
            if (given.present() && !given.is_null()) {
                value(a, prefix + a.name, given);
            } else if (a.required) {
                fail("'" + prefix + a.name + "' is required",
                     a.choices.empty() ? "pass it: " + (a.about.empty() ? a.name : a.about)
                                       : "pass one of: " + joined(a.choices));
            }
        }
    }

    [[noreturn]] void unknown(const Arguments& declared, const std::string& prefix,
                              std::string_view name) const {
        std::vector<std::string> names;
        for (const Argument& a : declared) {
            names.push_back(a.name);
        }
        fail("unknown argument '" + prefix + shown(name) + "'" + did_you_mean(name, names),
             names.empty() ? "call it with no arguments: {}"
                           : "pass only these arguments: " + joined(names));
    }
};

rpc::MutVal schema_of(rpc::MutDoc& doc, const Argument& a) {
    const auto out = doc.object();
    const auto set_int = [&](std::string_view key, std::int64_t n) {
        doc.set(out, key, doc.integer(n));
    };
    const auto set_length = [&](rpc::MutVal where) {
        if (a.max_length != Argument::common_length && a.choices.empty()) {
            doc.set(where, "maxLength", doc.integer(static_cast<std::int64_t>(a.max_length)));
        }
    };
    switch (a.type) {
    case Type::text: {
        doc.set(out, "type", doc.string("string"));
        set_length(out);
        if (!a.choices.empty()) {
            const auto values = doc.array();
            for (const std::string& choice : a.choices) {
                doc.push(values, doc.string(choice));
            }
            doc.set(out, "enum", values);
        }
        break;
    }
    case Type::integer:
        doc.set(out, "type", doc.string("integer"));
        set_int("minimum", a.min);
        if (a.max != INT64_MAX) {
            set_int("maximum", a.max);
        }
        break;
    case Type::flag:
        doc.set(out, "type", doc.string("boolean"));
        break;
    case Type::list: {
        doc.set(out, "type", doc.string("array"));
        const auto items = doc.object();
        doc.set(items, "type", doc.string("string"));
        set_length(items);
        doc.set(out, "items", items);
        set_int("maxItems", static_cast<std::int64_t>(a.max_items));
        break;
    }
    case Type::object:
        return input_schema(doc, a.fields);
    }
    if (const auto* n = std::get_if<std::int64_t>(&a.fallback)) {
        set_int("default", *n);
    } else if (const auto* flag = std::get_if<bool>(&a.fallback)) {
        doc.set(out, "default", doc.boolean(*flag));
    } else if (const auto* text = std::get_if<std::string>(&a.fallback)) {
        doc.set(out, "default", doc.string(*text));
    }
    return out;
}

} // namespace

namespace arg {

Argument text(std::string name, std::string about, std::size_t max_length) {
    Argument a;
    a.name = std::move(name);
    a.about = std::move(about);
    a.max_length = max_length;
    return a;
}

Argument choice(std::string name, std::vector<std::string> choices, std::string fallback,
                std::string about) {
    Argument a = text(std::move(name), std::move(about));
    a.choices = std::move(choices);
    if (!fallback.empty()) {
        a.fallback = std::move(fallback);
    }
    return a;
}

Argument integer(std::string name, std::int64_t min, std::int64_t max,
                 std::optional<std::int64_t> fallback, std::string about) {
    Argument a = text(std::move(name), std::move(about));
    a.type = Type::integer;
    a.min = min;
    a.max = max;
    if (fallback) {
        a.fallback = *fallback;
    }
    return a;
}

Argument flag(std::string name, std::string about, bool fallback) {
    Argument a = text(std::move(name), std::move(about));
    a.type = Type::flag;
    a.fallback = fallback;
    return a;
}

Argument list(std::string name, std::size_t max_items, std::string about) {
    Argument a = text(std::move(name), std::move(about));
    a.type = Type::list;
    a.max_items = max_items;
    return a;
}

Argument object(std::string name, Arguments fields, std::string about) {
    Argument a = text(std::move(name), std::move(about));
    a.type = Type::object;
    a.fields = std::move(fields);
    return a;
}

Argument required(Argument argument) {
    argument.required = true;
    return argument;
}

} // namespace arg

void check_declaration(const std::string& tool, const Arguments& arguments) {
    const auto bad = [&](const Argument& a, const std::string& problem) {
        throw core::InvariantError("mcp::check_declaration",
                                   "argument '" + a.name + "' of tool '" + tool + "' " + problem,
                                   "fix its row in engine/src/mcp/tools/");
    };
    std::set<std::string_view> names;
    for (const Argument& a : arguments) {
        if (a.name.empty() || !names.insert(a.name).second) {
            bad(a, "has no name, or another's");
        }
        const bool any = std::holds_alternative<std::monostate>(a.fallback);
        if (a.required && !any) {
            bad(a, "is required and has a default");
        }
        const auto* n = std::get_if<std::int64_t>(&a.fallback);
        const auto* text = std::get_if<std::string>(&a.fallback);
        const bool typed = any || (a.type == Type::integer && n != nullptr) ||
                           (a.type == Type::flag && std::holds_alternative<bool>(a.fallback)) ||
                           (a.type == Type::text && text != nullptr);
        if (!typed) {
            bad(a, "has a default of another type");
        }
        if (a.min > a.max || (n != nullptr && (*n < a.min || *n > a.max))) {
            bad(a, "has a default outside its range");
        }
        if (text != nullptr && std::ranges::find(a.choices, *text) == a.choices.end()) {
            bad(a, "has a default that is none of its choices");
        }
        if (a.type == Type::list && a.max_items == 0) {
            bad(a, "is a list that holds nothing");
        }
        check_declaration(tool, a.fields);
    }
}

rpc::MutVal input_schema(rpc::MutDoc& doc, const Arguments& arguments) {
    const auto out = doc.object();
    const auto properties = doc.object();
    const auto required = doc.array();
    bool any_required = false;
    for (const Argument& a : arguments) {
        const auto property = schema_of(doc, a);
        if (!a.about.empty()) {
            doc.set(property, "description", doc.string(a.about));
        }
        doc.set(properties, a.name, property);
        if (a.required) {
            any_required = true;
            doc.push(required, doc.string(a.name));
        }
    }
    doc.set(out, "type", doc.string("object"));
    doc.set(out, "properties", properties);
    if (any_required) {
        doc.set(out, "required", required);
    }
    doc.set(out, "additionalProperties", doc.boolean(false));
    return out;
}

ToolArgs::ToolArgs(const rpc::JsonValue& call, std::string tool, const Arguments& declared)
    : call_(call.is_null() ? rpc::JsonValue{} : call), tool_(std::move(tool)),
      declared_(&declared) {
    if (call_.present() && !call_.is_object()) {
        fail("arguments must be an object, got " + std::string(call_.type_name()),
             "pass the tool's arguments as a JSON object");
    }
    Check{tool_}.object(declared, "", call_);
}

void ToolArgs::fail(std::string problem, std::string fix) const {
    throw BadArgument(tool_, std::move(problem), std::move(fix));
}

const Argument& ToolArgs::declared(std::string_view name, Argument::Type type) const {
    const auto it = std::ranges::find(*declared_, name, &Argument::name);
    if (it == declared_->end() || it->type != type) {
        throw core::InvariantError("mcp::ToolArgs",
                                   tool_ + " reads '" + std::string(name) +
                                       "', which it does not declare with that type",
                                   "declare it in the tool's ToolSpec::arguments");
    }
    return *it;
}

rpc::JsonValue ToolArgs::get(std::string_view name) const {
    if (!call_.present()) {
        return {};
    }
    const rpc::JsonValue v = call_.field(name);
    return v.present() && !v.is_null() ? v : rpc::JsonValue{};
}

bool ToolArgs::has(std::string_view name) const {
    return get(name).present();
}

std::string ToolArgs::text(std::string_view name) const {
    const Argument& a = declared(name, Type::text);
    if (const auto v = get(name); v.present()) {
        return std::string(v.as_string());
    }
    const auto* fallback = std::get_if<std::string>(&a.fallback);
    return fallback != nullptr ? *fallback : std::string();
}

std::optional<std::int64_t> ToolArgs::optional_integer(std::string_view name) const {
    const Argument& a = declared(name, Type::integer);
    if (const auto v = get(name); v.present()) {
        return v.as_int();
    }
    const auto* fallback = std::get_if<std::int64_t>(&a.fallback);
    return fallback != nullptr ? std::optional(*fallback) : std::nullopt;
}

std::int64_t ToolArgs::integer(std::string_view name) const {
    const auto n = optional_integer(name);
    if (!n) {
        throw core::InvariantError("mcp::ToolArgs",
                                   tool_ + " reads '" + std::string(name) +
                                       "', which has no default and may be left out",
                                   "give it one, or read it with optional_integer");
    }
    return *n;
}

bool ToolArgs::flag(std::string_view name) const {
    const Argument& a = declared(name, Type::flag);
    const auto v = get(name);
    return v.present() ? v.as_bool() : std::get<bool>(a.fallback);
}

std::vector<std::string> ToolArgs::list(std::string_view name) const {
    static_cast<void>(declared(name, Type::list));
    std::vector<std::string> out;
    const auto v = get(name);
    if (v.is_string()) {
        out.emplace_back(v.as_string());
    } else if (v.present()) {
        for (const auto& item : v.elements()) {
            out.emplace_back(item.as_string());
        }
    }
    return out;
}

ToolArgs ToolArgs::object(std::string_view name) const {
    return {get(name), tool_, declared(name, Type::object).fields};
}

std::size_t ToolArgs::cursor() const {
    const std::string c = text("cursor");
    if (c.empty()) {
        return 0;
    }
    std::size_t offset = 0;
    const char* first = c.data() + 1;
    const char* last = c.data() + c.size();
    const auto [end, problem] = std::from_chars(first, last, offset);
    if (c.size() < 2 || c.front() != 'p' || end != last || problem != std::errc{}) {
        fail("cursor \"" + shown(c) + "\" is not one this server issued",
             "pass the cursor from the previous answer's next: line, or omit it");
    }
    return offset;
}

std::string make_cursor(std::size_t offset) {
    return "p" + std::to_string(offset);
}

} // namespace ulsp::mcp
