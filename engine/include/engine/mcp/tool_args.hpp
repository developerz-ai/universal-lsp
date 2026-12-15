// Typed, strict reading of a tool call's `arguments`. A wrong type, a value
// out of range or an unknown key is a `BadArgument` naming the key, what was
// expected and the valid keys — answered as `isError` (MCP 2025-11-25: bad
// tool arguments are a tool error), so the agent corrects the call itself.
// Booleans are strict: `"yes"` is never read as true.
#ifndef ULSP_ENGINE_MCP_TOOL_ARGS_HPP
#define ULSP_ENGINE_MCP_TOOL_ARGS_HPP

#include "engine/core/error.hpp"
#include "engine/rpc/json.hpp"

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::mcp {

class BadArgument final : public core::Error {
public:
    BadArgument(const std::string& tool, std::string problem, std::string fix)
        : core::Error(core::ErrorCode::protocol, "tool " + tool, std::move(problem),
                      std::move(fix)) {}
};

class ToolArgs {
public:
    /// `known`: every key the tool accepts (`projectPath` is always accepted).
    ToolArgs(const rpc::JsonValue& arguments, std::string tool,
             std::initializer_list<std::string_view> known);

    bool has(std::string_view key) const;

    std::optional<std::string> string(std::string_view key, std::size_t max_bytes) const;
    std::string require_string(std::string_view key, std::size_t max_bytes) const;

    std::optional<std::int64_t> integer(std::string_view key, std::int64_t min,
                                        std::int64_t max) const;

    bool boolean(std::string_view key, bool fallback) const;

    /// A string or an array of strings, as a list.
    std::vector<std::string> strings(std::string_view key, std::size_t max_items,
                                     std::size_t max_bytes) const;

    /// A nested object accepting only `known` keys; nullopt when absent.
    std::optional<ToolArgs> object(std::string_view key,
                                   std::initializer_list<std::string_view> known) const;

    /// One of `allowed`; `fallback` when absent.
    std::string choice(std::string_view key, std::initializer_list<std::string_view> allowed,
                       std::string_view fallback) const;

    /// A `cursor` from an earlier page: the offset it encodes (0 when absent).
    std::size_t cursor() const;

    [[noreturn]] void fail(std::string problem, std::string fix) const;

    const std::string& tool() const noexcept { return tool_; }

private:
    ToolArgs(const rpc::JsonValue& arguments, std::string tool, std::vector<std::string> known);

    rpc::JsonValue get(std::string_view key) const;

    rpc::JsonValue arguments_;
    std::string tool_;
    std::vector<std::string> known_;
};

/// The opaque `cursor` for a page starting at `offset`.
std::string make_cursor(std::size_t offset);

} // namespace ulsp::mcp

#endif // ULSP_ENGINE_MCP_TOOL_ARGS_HPP
