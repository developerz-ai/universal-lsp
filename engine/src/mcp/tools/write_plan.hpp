// The write tools' shared commit path (gold-standards mcp-write-safety):
// preview by default, the same diff on apply, refuse an edit that adds parse
// errors or harms a definition it is not about (edit/definition_guard.hpp;
// nothing is written then), refuse a file that drifted since
// indexing, write nothing when any file cannot be replaced, and one audit
// line per call.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_WRITE_PLAN_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_WRITE_PLAN_HPP

#include "engine/edit/definition_guard.hpp"
#include "engine/edit/text_edit.hpp"
#include "engine/mcp/code_tools.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace ulsp::mcp::detail {

struct FilePlan {
    std::uint32_t file = 0; // index into the snapshot's files
    std::string before;     // the file's current (fresh) text
    std::vector<edit::TextEdit> edits;
    /// The definition of the file the edits are about; every other one has to stay as it is.
    edit::Aim aim{};
};

/// The uses a caller has read and wants left as they are (`keep`): `path:line`,
/// or a file or directory for every use in it.
class Keep {
public:
    explicit Keep(std::vector<std::string> places);

    /// `line` is 1-based.
    bool covers(std::string_view path, std::uint32_t line) const;

    bool empty() const noexcept { return places_.empty(); }

    /// These and `more` (`path:line` each), as the JSON array a call takes.
    std::string json(const std::vector<std::string>& more = {}) const;

private:
    std::vector<std::string> places_;
    /// Each as a path is written, a directory without its last slash: a rename may ask of ten
    /// thousand places, and be told as many.
    std::set<std::string, std::less<>> known_;
};

struct WriteRequest {
    std::string tool;
    /// What the call targets, for the summary and the audit line.
    std::string target;
    std::vector<FilePlan> files;
    bool apply = false;
    /// This call, naming its symbol by handle: with `apply` it is what a preview offers.
    render::Call again;
    /// Under the diff, in the preview and after the write alike.
    std::string notes;
    /// The file that is written last, an index into the snapshot's files: with its old text the
    /// same call finds what is left to do, should this one be killed half way.
    std::optional<std::uint32_t> last{};
    /// Test seam (edit::ReplaceFault).
    edit::ReplaceFault fault;
};

/// The file's text when it still holds what the index saw; nullopt (and
/// `frame` refused) when it drifted or vanished.
std::optional<std::string> fresh_text(const ToolEnv& env, std::uint32_t file, render::Frame& frame);

/// The language the index read `file` in.
const analysis::parse::Language& language_of(const indexer::IndexSnapshot& snap,
                                             std::uint32_t file);

/// `- kind name (path:line)` of a definition of a file, as an answer lists it.
std::string definition_line(const edit::Definitions& in, std::string_view path, std::uint32_t row);

/// Whether the edit of one file would break it: its syntax, or a definition the edit is not
/// about. `frame` says so then.
bool refuses(const ToolEnv& env, const WriteRequest& request, const FilePlan& plan,
             std::string_view after_text, render::Frame& frame);

/// The one line a call of a write tool leaves in the log: `result`, and what else there is to say.
void audit(const ToolEnv& env, const WriteRequest& request, const std::string& result);

/// Offers `call`. False where it is too long to be told again: its caller has it.
bool offer(render::Frame& frame, render::Call call);

/// Offers the call that writes what a preview showed.
void offer_apply(render::Frame& frame, const render::Call& again);

/// What an answer has for its notes and diffs, next to `again` offered in two ways.
std::size_t room_beside(const render::Frame& frame, const render::Call& again);

/// What of `room` the names of files may take that have no room for their diffs (BoundedDiff).
std::size_t room_for_names(const std::vector<std::string>& paths);

/// What `edits` write in the file at `path`, on whatever lines that is by now.
std::string written_in(std::string_view path, std::string_view before,
                       const std::vector<edit::TextEdit>& edits);

/// Whether `request` applies another thing than the session saw in the preview of the same call:
/// `writes`, one for each file, is not what that showed. Then a preview is the answer again. What
/// is shown, and what `keep` leaves out of it, is told in its notes and is no other thing.
bool is_news(const ToolEnv& env, const WriteRequest& request, std::vector<std::string> writes);

/// Makes `preview`, of `what`, the answer to an apply that is_news.
void refuse_news(render::Frame& preview, const WriteRequest& request, const std::string& what);

render::Frame commit(const ToolEnv& env, const WriteRequest& request);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_WRITE_PLAN_HPP
