// What the edits of a file do to the definitions they are not about
// (engine/edit/definition_guard.hpp).
#include "engine/core/one_line.hpp"
#include "mcp/tools/bounded_lists.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/write_plan.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::mcp::detail {
namespace {

/// What a file of a plan declares, before its edits and with them.
struct Declared {
    edit::Definitions before;
    edit::Definitions after;
    std::vector<edit::Harm> harmed; // none is looked for where the syntax is broken
};

Declared declared_by(const ToolEnv& env, const FilePlan& plan, std::string_view after_text) {
    const auto& languages = env.snap->languages();
    const auto& language = language_of(*env.snap, plan.file);
    const auto stop = env.deadline.stop();
    Declared out{
        .before = edit::read_definitions(languages, language, plan.before, plan.aim.row, stop),
        .after =
            edit::read_definitions(languages, language, after_text, analysis::extract::kNone, stop),
        .harmed = {}};
    if (out.after.syntax_errors <= out.before.syntax_errors) {
        out.harmed = edit::harm(out.before, plan.edits, out.after, plan.aim);
    }
    return out;
}

bool is_whole(const Declared& read) {
    return read.after.syntax_errors <= read.before.syntax_errors && read.harmed.empty();
}

} // namespace

bool stands(const ToolEnv& env, const FilePlan& plan, std::string_view after_text) {
    return is_whole(declared_by(env, plan, after_text));
}

bool refuses(const ToolEnv& env, const WriteRequest& request, const FilePlan& plan,
             std::string_view after_text, render::Frame& f) {
    const auto& path = env.snap->files()[plan.file]->path;
    const auto read = declared_by(env, plan, after_text);
    if (is_whole(read)) {
        return false;
    }
    const auto& [before, after, harmed] = read;
    std::string why;
    if (after.syntax_errors > before.syntax_errors) {
        why = "parse_errors";
        f.summary = "the edit would add " +
                    std::to_string(after.syntax_errors - before.syntax_errors) +
                    " parse errors to " + path + "; nothing was written";
        f.body = "\nfix: write a text that parses, then make the call again\n";
    } else {
        why = "other_definitions";
        f.summary = request.target + ": it would change " + std::to_string(harmed.size()) +
                    (harmed.size() == 1 ? " other definition" : " other definitions") + " of " +
                    path + "; nothing was written";
        f.body = "\nother definitions it would change (" + std::to_string(harmed.size()) + "):\n";
        constexpr std::size_t listed = 20;
        for (std::size_t i = 0; i < std::min(harmed.size(), listed); ++i) {
            f.body += definition_line(before, path, harmed[i].row) + "  " +
                      (harmed[i].change.empty() ? "would be gone" : harmed[i].change) + "\n";
        }
        if (harmed.size() > listed) {
            f.body += "- +" + std::to_string(harmed.size() - listed) + " more\n";
        }
        f.body += "fix: write a text that leaves them as they are, or edit the file by hand\n";
    }
    f.status = "refused";
    const auto taken = f.body.size() + around_the_body;
    BoundedDiff shown(f.cap > taken ? f.cap - taken : 0);
    shown.add(path, core::visible(edit::unified_diff(path, plan.before, plan.edits)),
              plan.edits.size());
    f.body = shown.text() + f.body;
    audit(env, request, "refused_" + why + " file=" + path);
    return true;
}

} // namespace ulsp::mcp::detail
