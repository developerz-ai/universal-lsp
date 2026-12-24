// The arguments of a tool, declared once. `tools/list` prints its input schema from the
// declaration, every call is checked against it before the handler runs, and what a call
// leaves out is answered with the default written there: the schema cannot say one thing
// and the tool do another (ADR 0012; tests/engine/contract/ pins the result).
//
// A wrong type, a value out of range or an unknown name is a `BadArgument` that says what
// was expected, so the agent corrects the call itself. Types are strict: `"yes"` is never
// read as true. `null` is an argument left out, and one string is a list of one.
#ifndef ULSP_ENGINE_MCP_TOOL_ARGS_HPP
#define ULSP_ENGINE_MCP_TOOL_ARGS_HPP

#include "engine/core/error.hpp"
#include "engine/rpc/json.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace ulsp::mcp {

class BadArgument final : public core::Error {
public:
    BadArgument(const std::string& tool, std::string problem, std::string fix)
        : core::Error(core::ErrorCode::protocol, "tool " + tool, std::move(problem),
                      std::move(fix)) {}
};

struct Argument {
    enum class Type : std::uint8_t { text, integer, flag, list, object };

    /// Characters of a text or of a list's item. The schema names another limit only.
    static constexpr std::size_t common_length = 4096;

    std::string name;
    Type type = Type::text;
    /// For the model deciding what to pass; "" when name, type and default say it.
    std::string about;
    bool required = false;
    /// What a call that leaves it out gets; nothing: the tool sees it was left out.
    std::variant<std::monostate, std::int64_t, bool, std::string> fallback;
    std::int64_t min = 0;
    std::int64_t max = INT64_MAX;
    std::size_t max_length = common_length;
    std::size_t max_items = 0;
    /// The only values of a text; empty: any.
    std::vector<std::string> choices;
    /// An object's own arguments.
    std::vector<Argument> fields;
};

using Arguments = std::vector<Argument>;

/// How a tool's row is written: `arg::required(arg::text("query", "...", 2000))`.
namespace arg {

Argument text(std::string name, std::string about = {},
              std::size_t max_length = Argument::common_length);
/// `fallback` "": left out when left out.
Argument choice(std::string name, std::vector<std::string> choices, std::string fallback,
                std::string about = {});
Argument integer(std::string name, std::int64_t min, std::int64_t max,
                 std::optional<std::int64_t> fallback, std::string about = {});
Argument flag(std::string name, std::string about, bool fallback = false);
Argument list(std::string name, std::size_t max_items, std::string about = {});
Argument object(std::string name, Arguments fields, std::string about = {});
Argument required(Argument argument);

} // namespace arg

/// Throws InvariantError for a declaration that contradicts itself (a name twice, a
/// default outside the range): a bug in this repo, found when the tool is registered.
void check_declaration(const std::string& tool, const Arguments& arguments);

/// The JSON Schema of `arguments`: closed, every default in it.
rpc::MutVal input_schema(rpc::MutDoc& doc, const Arguments& arguments);

/// The arguments of one call. Every getter names a declared argument and throws
/// InvariantError for any other.
class ToolArgs {
public:
    /// Checks all of `call` (a JSON object, or absent) against `declared`, which must
    /// outlive this object. Throws BadArgument.
    ToolArgs(const rpc::JsonValue& call, std::string tool, const Arguments& declared);

    /// The call passed it (a default does not count).
    bool has(std::string_view name) const;

    /// The text passed, or its default, or "".
    std::string text(std::string_view name) const;
    /// The integer passed, or its default.
    std::int64_t integer(std::string_view name) const;

    std::size_t count(std::string_view name) const {
        return static_cast<std::size_t>(integer(name));
    }

    /// The integer passed, for an argument whose default is the tool's own business.
    std::optional<std::int64_t> optional_integer(std::string_view name) const;

    std::optional<std::size_t> optional_count(std::string_view name) const {
        const auto n = optional_integer(name);
        return n ? std::optional(static_cast<std::size_t>(*n)) : std::nullopt;
    }

    bool flag(std::string_view name) const;
    std::vector<std::string> list(std::string_view name) const;
    /// The object's own arguments; none passed when the call left the object out.
    ToolArgs object(std::string_view name) const;

    /// The offset the `cursor` of an earlier page encodes; 0 when absent.
    std::size_t cursor() const;

    /// For what one declaration cannot say: an argument that needs another.
    [[noreturn]] void fail(std::string problem, std::string fix) const;

    const std::string& tool() const noexcept { return tool_; }

    /// As the client sent it.
    const rpc::JsonValue& call() const noexcept { return call_; }

private:
    const Argument& declared(std::string_view name, Argument::Type type) const;
    rpc::JsonValue get(std::string_view name) const;

    rpc::JsonValue call_;
    std::string tool_;
    const Arguments* declared_;
};

/// The opaque `cursor` for a page starting at `offset`.
std::string make_cursor(std::size_t offset);

} // namespace ulsp::mcp

#endif // ULSP_ENGINE_MCP_TOOL_ARGS_HPP
