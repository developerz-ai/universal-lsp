// The frame every MCP tool answer is text inside (gold-standards
// tools-and-mcp: status, summary, next — here as plain lines, ADR 0012 keeps
// answers text). The body is the tool's own layout; `explore`'s is the
// dz-parsed one, which the frame lines around it never disturb.
//
//   status: ok
//   summary: <one line>
//   index: epoch 12 · pending 3 files
//   root: <the workspace, when the client started below it>
//   problem: <what keeps the workspace from following the disk, and the fix>
//   <blank>
//   <body>
//   <blank>
//   next: <a call to make as it stands: over MCP a tool and the JSON of its arguments, in a
//         shell a command>
#ifndef ULSP_ENGINE_RENDER_TEXT_FRAME_HPP
#define ULSP_ENGINE_RENDER_TEXT_FRAME_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/render/budget.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::render {

/// A call an answer offers next. Structured, so whoever sends the answer can still say
/// which repository it is about, and a line can never be anything but a call.
struct Call {
    std::string tool;
    /// Name and value, the value as JSON.
    std::vector<std::pair<std::string, std::string>> arguments;

    /// This call with `name` set to `json`.
    Call with(std::string_view name, std::string json) const;
    /// This call without `name`.
    Call without(std::string_view name) const;

    friend bool operator==(const Call&, const Call&) = default;
};

/// `tool {"name":value,...}`: the call as an MCP client makes it.
std::string to_string(const Call& call);

/// How the front end an answer is for writes a call, so that its reader can make it as it
/// stands. "": it has no such call, and none is offered.
using CallWriter = std::function<std::string(const Call&)>;

/// A definition's source as an answer shows it. Whether all of it was shown is known only
/// once the answer is rendered: a budget, a gap or the cap may have cut it.
struct ShownSource {
    std::string key;
    std::string lines;
};

struct Frame {
    /// ok | partial | not_found | refused | preview | applied
    std::string status = "ok";
    std::string summary;
    /// `freshness(snapshot)`; empty: no index line (an answer not from an index).
    std::string freshness;
    /// What the paths are relative to, when the client may take it for another directory.
    std::string root;
    /// What is wrong with the workspace and how to fix it (HostStatus::problem), when the
    /// answer comes from the state before that: an `ulsp.toml` that is broken now.
    std::string problem;
    std::string body;
    std::vector<Call> next;
    /// The definitions whose source `body` means to hold.
    std::vector<ShownSource> sources;
    /// Seconds after which a retry can see more (a deadline cut the answer short, or files
    /// are still being indexed).
    std::optional<unsigned> retry_after_s;
    /// The rendered answer never exceeds this; the body is what gives way
    /// (budget.hpp `enforce_cap`), never a `next` call.
    std::size_t cap = max_budget_chars;
};

/// `epoch N · pending K files` (+ `· not reconciled` before the first walk).
/// Counts only: a pending path listed here would read as a citation.
std::string freshness(const indexer::IndexStatus& status);

/// What an answer may claim that `index` was asked for. One that is not whole knows neither
/// that something is not there nor that a list has everything: `ok` and `not_found` become
/// `partial`, to be asked again, and the summary of any status but an error's says what is
/// missing. `cut` is what kept a request the deadline cut short, else "". Every front-end has
/// its frames pass here, so no tool has to think of it.
void qualify(Frame& frame, const indexer::IndexStatus& index, std::string_view cut = {});

/// `written`: MCP's form, or a shell's (cli/command_line.hpp).
std::string render(const Frame& frame, const CallWriter& written = to_string);

/// A JSON string literal of `text` (quotes, backslashes, control bytes
/// escaped): the arguments in a `next:` call.
std::string quote(std::string_view text);

/// A JSON array of string literals.
std::string quote(const std::vector<std::string>& texts);

} // namespace ulsp::render

#endif // ULSP_ENGINE_RENDER_TEXT_FRAME_HPP
