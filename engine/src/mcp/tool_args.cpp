#include "engine/mcp/tool_args.hpp"

#include <algorithm>
#include <charconv>

namespace ulsp::mcp {
namespace {

std::string list(const std::vector<std::string>& words) {
    std::string out;
    for (const auto& w : words) {
        out += (out.empty() ? "" : ", ") + w;
    }
    return out;
}

} // namespace

namespace {

std::vector<std::string> with_project_path(std::initializer_list<std::string_view> known) {
    std::vector<std::string> out(known.begin(), known.end());
    out.emplace_back("projectPath");
    return out;
}

} // namespace

ToolArgs::ToolArgs(const rpc::JsonValue& arguments, std::string tool,
                   std::initializer_list<std::string_view> known)
    : ToolArgs(arguments, std::move(tool), with_project_path(known)) {}

ToolArgs::ToolArgs(const rpc::JsonValue& arguments, std::string tool,
                   std::vector<std::string> known)
    : arguments_(arguments), tool_(std::move(tool)), known_(std::move(known)) {
    if (!arguments_.present() || arguments_.is_null()) {
        return;
    }
    yyjson_val* key = nullptr;
    yyjson_obj_iter iter = yyjson_obj_iter_with(arguments_.raw());
    while ((key = yyjson_obj_iter_next(&iter)) != nullptr) {
        const std::string_view name(yyjson_get_str(key), yyjson_get_len(key));
        if (std::find(known_.begin(), known_.end(), name) == known_.end()) {
            fail("unknown argument '" + std::string(name) + "'",
                 "pass only these arguments: " + list(known_));
        }
    }
}

void ToolArgs::fail(std::string problem, std::string fix) const {
    throw BadArgument(tool_, std::move(problem), std::move(fix));
}

rpc::JsonValue ToolArgs::get(std::string_view key) const {
    if (!arguments_.present() || arguments_.is_null()) {
        return {};
    }
    const rpc::JsonValue v = arguments_.field(key);
    return v.present() && !v.is_null() ? v : rpc::JsonValue{};
}

std::optional<ToolArgs> ToolArgs::object(std::string_view key,
                                         std::initializer_list<std::string_view> known) const {
    const rpc::JsonValue v = get(key);
    if (!v.present()) {
        return std::nullopt;
    }
    if (!v.is_object()) {
        fail("'" + std::string(key) + "' must be an object, got " + std::string(v.type_name()),
             "pass an object");
    }
    return ToolArgs(v, tool_, std::vector<std::string>(known.begin(), known.end()));
}

bool ToolArgs::has(std::string_view key) const {
    return get(key).present();
}

std::optional<std::string> ToolArgs::string(std::string_view key, std::size_t max_bytes) const {
    const rpc::JsonValue v = get(key);
    if (!v.present()) {
        return std::nullopt;
    }
    if (!v.is_string()) {
        fail("'" + std::string(key) + "' must be a string, got " + std::string(v.type_name()),
             "pass a string");
    }
    const std::string_view s = v.as_string();
    if (s.size() > max_bytes) {
        fail("'" + std::string(key) + "' is " + std::to_string(s.size()) + " bytes; the limit is " +
                 std::to_string(max_bytes),
             "shorten it");
    }
    return std::string(s);
}

std::string ToolArgs::require_string(std::string_view key, std::size_t max_bytes) const {
    auto s = string(key, max_bytes);
    if (!s || s->empty()) {
        fail("'" + std::string(key) + "' is required",
             "pass a non-empty string as " + std::string(key));
    }
    return *s;
}

std::optional<std::int64_t> ToolArgs::integer(std::string_view key, std::int64_t min,
                                              std::int64_t max) const {
    const rpc::JsonValue v = get(key);
    if (!v.present()) {
        return std::nullopt;
    }
    if (!yyjson_is_int(v.raw())) {
        fail("'" + std::string(key) + "' must be an integer, got " + std::string(v.type_name()),
             "pass an integer from " + std::to_string(min) + " to " + std::to_string(max));
    }
    const std::int64_t n = yyjson_is_uint(v.raw()) && yyjson_get_uint(v.raw()) > INT64_MAX
                               ? max + 1
                               : yyjson_get_sint(v.raw());
    if (n < min || n > max) {
        fail("'" + std::string(key) + "' is " + std::to_string(n) + ", outside " +
                 std::to_string(min) + ".." + std::to_string(max),
             "pass an integer from " + std::to_string(min) + " to " + std::to_string(max));
    }
    return n;
}

bool ToolArgs::boolean(std::string_view key, bool fallback) const {
    const rpc::JsonValue v = get(key);
    if (!v.present()) {
        return fallback;
    }
    if (!yyjson_is_bool(v.raw())) {
        fail("'" + std::string(key) + "' must be true or false, got " + std::string(v.type_name()),
             "pass a JSON boolean");
    }
    return v.as_bool();
}

std::vector<std::string> ToolArgs::strings(std::string_view key, std::size_t max_items,
                                           std::size_t max_bytes) const {
    const rpc::JsonValue v = get(key);
    std::vector<std::string> out;
    if (!v.present()) {
        return out;
    }
    if (v.is_string()) {
        out.emplace_back(string(key, max_bytes).value_or(""));
        return out;
    }
    if (!v.is_array()) {
        fail("'" + std::string(key) + "' must be an array of strings, got " +
                 std::string(v.type_name()),
             "pass [\"...\", ...]");
    }
    const auto items = v.elements();
    if (items.size() > max_items) {
        fail("'" + std::string(key) + "' has " + std::to_string(items.size()) +
                 " items; the limit is " + std::to_string(max_items),
             "split the call");
    }
    for (const auto& item : items) {
        if (!item.is_string() || item.as_string().size() > max_bytes) {
            fail("'" + std::string(key) + "' items must be strings of at most " +
                     std::to_string(max_bytes) + " bytes",
                 "pass [\"...\", ...]");
        }
        out.emplace_back(item.as_string());
    }
    return out;
}

std::string ToolArgs::choice(std::string_view key, std::initializer_list<std::string_view> allowed,
                             std::string_view fallback) const {
    const auto s = string(key, 64);
    if (!s) {
        return std::string(fallback);
    }
    if (std::find(allowed.begin(), allowed.end(), *s) == allowed.end()) {
        std::vector<std::string> names(allowed.begin(), allowed.end());
        fail("'" + std::string(key) + "' is \"" + *s + "\"", "use one of: " + list(names));
    }
    return *s;
}

std::size_t ToolArgs::cursor() const {
    const auto c = string("cursor", 32);
    if (!c) {
        return 0;
    }
    std::size_t offset = 0;
    const char* first = c->data() + 1;
    const char* last = c->data() + c->size();
    if (c->size() < 2 || c->front() != 'p' || std::from_chars(first, last, offset).ptr != last) {
        fail("cursor \"" + *c + "\" is not one this server issued",
             "pass the cursor from the previous answer's next: line, or omit it");
    }
    return offset;
}

std::string make_cursor(std::size_t offset) {
    return "p" + std::to_string(offset);
}

} // namespace ulsp::mcp
