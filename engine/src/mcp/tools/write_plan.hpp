// The write tools' shared commit path (gold-standards mcp-write-safety):
// preview by default, the same diff on apply, refuse an edit that adds parse
// errors or harms a definition it is not about (edit/definition_guard.hpp;
// nothing is written then), refuse a file that drifted since
// indexing, write nothing when any file cannot be replaced, and one audit
// line per call.
#ifndef ULSP_ENGINE_SRC_MCP_TOOLS_WRITE_PLAN_HPP
#define ULSP_ENGINE_SRC_MCP_TOOLS_WRITE_PLAN_HPP

#include "engine/core/hash.hpp"
#include "engine/edit/definition_guard.hpp"
#include "engine/edit/text_edit.hpp"
#include "engine/mcp/code_tools.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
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
/// or a file or directory for every use in it, proven or not.
class Keep {
public:
    Keep() = default;
    /// `places` below `root`, relative to it or absolute.
    Keep(const std::filesystem::path& root, std::vector<std::string> places);

    /// `line` is 1-based. Every entry that has the place is of use from then on.
    bool covers(std::string_view path, std::uint32_t line) const;

    /// Whether an entry is this very line, and not all of a file: of use from then on, too.
    bool names(std::string_view path, std::uint32_t line) const;

    /// The entries that had none of the places asked of so far, as they were given.
    std::vector<std::string> idle() const;

    bool empty() const noexcept { return places_.empty(); }

    /// These and `more` (`path:line` each), as the JSON array a call takes.
    std::string json(const std::vector<std::string>& more = {}) const;

private:
    /// Whether some entry is `place`.
    bool look_up(std::string_view place) const;

    std::vector<std::string> places_;
    /// By how the index spells a path, a directory without its last slash, the root as "": a
    /// rename may ask of ten thousand places, and be told as many. Each with its index.
    std::multimap<std::string, std::size_t, std::less<>> known_;
    mutable std::vector<bool> of_use_; // one call's, on its thread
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
    /// `keep` leaves out edits that the call makes without it.
    bool keeps_edits = false;
    /// Why the session has to be shown this before it is written, though it never had a preview of
    /// it (taken_for); "": it has not.
    std::string ask_first{};
    /// The file that is written last, an index into the snapshot's files: with its old text the
    /// same call finds what is left to do, should this one be killed half way.
    std::optional<std::uint32_t> last{};
    /// The path that this file has from then on; "" where it keeps its own.
    std::string last_to{};
    /// Test seam (edit::ReplaceFault).
    edit::ReplaceFault fault;
};

/// The file's text when it still holds what the index saw; nullopt (and
/// `frame` refused) when it drifted or vanished.
std::optional<std::string> fresh_text(const ToolEnv& env, std::uint32_t file, render::Frame& frame);

/// The WriteRequest::ask_first of a call whose `spec` is not all of the name of `row`: sent a
/// second time, `Till.open` goes on to `Shop.Till.open`. "" where is_named_whole().
std::string taken_for(const ToolEnv& env, std::string_view spec, analysis::index::Row row);

/// The language the index read `file` in.
const analysis::parse::Language& language_of(const indexer::IndexSnapshot& snap,
                                             std::uint32_t file);

/// `- kind name (path:line)` of a definition of a file, as an answer lists it.
std::string definition_line(const edit::Definitions& in, std::string_view path, std::uint32_t row);

/// The lines above the body, and a few places to keep in a call that is offered.
inline constexpr std::size_t around_the_body = 3000;

/// Whether the edits of `plan`, which make `after_text` of its file, leave it whole: its syntax,
/// and each definition they are not about. From any thread.
bool stands(const ToolEnv& env, const FilePlan& plan, std::string_view after_text);

/// Whether they do not. `frame` says so then.
bool refuses(const ToolEnv& env, const WriteRequest& request, const FilePlan& plan,
             std::string_view after_text, render::Frame& frame);

/// The one line a call of a write tool leaves in the log: `result`, and what else there is to say.
void audit(const ToolEnv& env, const WriteRequest& request, const std::string& result);

/// The refusal of a call whose `keep` has entries where no use is: whatever they were to name, the
/// call is about to write it. Nullopt when each has one. Only once every place was asked of.
std::optional<render::Frame> refuse_idle(const ToolEnv& env, const WriteRequest& request,
                                         const Keep& keep);

/// Offers `call`. False where it is too long to be told again: its caller has it.
bool offer(render::Frame& frame, render::Call call);

/// Offers the call that writes what a preview showed.
void offer_apply(render::Frame& frame, const render::Call& again);

/// What an answer has for its notes and diffs, next to `again` offered in two ways.
std::size_t room_beside(const render::Frame& frame, const render::Call& again);

/// What of `room` the names of files may take that have no room for their diffs (BoundedDiff).
std::size_t room_for_names(const std::vector<std::string>& paths);

/// All that a preview shows of `edits` of the file at `path`, which holds `before`: what they
/// write and where, and what stands around that. The same for the same bytes alone.
std::string written_in(std::string_view path, std::string_view before,
                       const std::vector<edit::TextEdit>& edits);

/// What a session knows `call` by, however it is written: an apply is the call of its preview.
core::Hash128 call_key(const ToolEnv& env, const render::Call& call);

/// Why the session has to be shown what `request` applies before it is written: `writes`,
/// written_in() of each file, is not what the preview of the same call showed, or nobody knows what
/// that showed, or it has an `ask_first` and never had a preview. "" where it may be written: it
/// was shown, or there was nothing to show. Throws Cancelled where nobody waits for the answer any
/// more: nothing counts as shown to him then, and nothing is written for him. Any tool that shows a
/// plan before it writes asks here, once it shows `writes` whatever this says: it is kept as shown.
/// A `keep` that says more than the preview's makes no other call, unless it `keeps_edits`. The
/// same `keep` never does, whatever stands in its places since.
std::string_view to_show_first(const ToolEnv& env, const WriteRequest& request,
                               std::vector<std::string> writes);

/// Makes `preview`, of `what`, the answer to an apply that is to be shown first, and `why`.
void refuse_unshown(render::Frame& preview, const WriteRequest& request, std::string_view why,
                    const std::string& what);

/// The preview of `request`, or what came of writing it. Each file is read again with its edits,
/// which for a name in thousands of them takes minutes: of a preview those that the time of the
/// answer is up for are not, and it says so. Nothing is written before all are.
render::Frame commit(const ToolEnv& env, const WriteRequest& request);

} // namespace ulsp::mcp::detail

#endif // ULSP_ENGINE_SRC_MCP_TOOLS_WRITE_PLAN_HPP
