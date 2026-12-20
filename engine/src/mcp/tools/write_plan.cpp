#include "mcp/tools/write_plan.hpp"

#include "analysis/parse/language_registry.hpp"
#include "engine/session/workspace_host.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>

namespace ulsp::mcp::detail {

std::optional<std::string> fresh_text(const ToolEnv& env, std::uint32_t file,
                                      render::Frame& frame) {
    const auto& rec = *env.snap->files()[file];
    auto src = render::SourceFile::read(env.root, rec);
    if (src.state() == render::SourceFile::State::fresh) {
        return src.text();
    }
    frame.status = "refused";
    frame.summary = rec.path + (src.state() == render::SourceFile::State::missing
                                    ? " is gone from disk"
                                    : " changed on disk since it was indexed");
    frame.body = "Positions from the index no longer match the file, so no edit was planned.\n";
    frame.next.push_back("settle {}");
    return std::nullopt;
}

namespace {

/// The frame of an apply that did not write every file: refused (a file
/// drifted) or error, with exactly what was and was not written.
render::Frame unfinished(const WriteRequest& request, const std::vector<std::string>& paths,
                         const edit::ReplaceOutcome& outcome) {
    render::Frame f;
    const bool drifted = std::all_of(outcome.blocked.begin(), outcome.blocked.end(),
                                     [](const auto& b) { return b.drifted; }) &&
                         !outcome.failed;
    const auto& first = outcome.failed ? *outcome.failed : outcome.blocked.front();
    f.status = drifted ? "refused" : "error";
    f.summary = request.target + ": " +
                (outcome.failed ? "wrote " + std::to_string(outcome.written) + " of " +
                                      std::to_string(paths.size()) + " files, then "
                                : std::string("nothing was written: ")) +
                first.problem;
    for (const auto& b : outcome.blocked) {
        f.body += "cause: " + b.problem + "\nfix: " + b.fix + "\n";
    }
    if (outcome.failed) {
        f.body += "cause: " + first.problem + "\nfix: " + first.fix +
                  "\nretry: settle, then plan the edit again\n";
        for (std::size_t i = 0; i < paths.size(); ++i) {
            f.body += (i < outcome.written ? "written: " : "not written: ") + paths[i] + "\n";
        }
    } else {
        f.body += "retry: after the fix, same call\n";
    }
    f.next.push_back("settle {}");
    return f;
}

} // namespace

render::Frame commit(const ToolEnv& env, const WriteRequest& request) {
    const auto& snap = *env.snap;
    const auto owned = env.host != nullptr ? env.host->language_registry() : nullptr;
    const auto& registry = owned ? *owned : analysis::parse::LanguageRegistry::builtin();
    render::Frame f;
    std::string diff;
    std::vector<std::string> paths;
    std::vector<edit::Replacement> files;
    std::size_t edits = 0;
    for (const auto& plan : request.files) {
        const auto& rec = *snap.files()[plan.file];
        paths.push_back(rec.path);
        files.push_back(
            {env.root / rec.path, plan.before, edit::apply_edits(plan.before, plan.edits)});
        edits += plan.edits.size();
        const auto* language = registry.find(rec.extracted->summary().language);
        if (language != nullptr) {
            const auto was = edit::syntax_error_count(*language, plan.before);
            const auto now = edit::syntax_error_count(*language, files.back().after);
            if (now > was) {
                f.status = "refused";
                f.summary = "the edit would add " + std::to_string(now - was) +
                            " parse errors to " + rec.path + "; nothing was written";
                f.body = edit::unified_diff(rec.path, plan.before, plan.edits);
                f.next.push_back("fix the text so it parses, then call " + request.tool + " again");
                if (env.host != nullptr) {
                    env.host->audit("tool=" + request.tool + " target=" + request.target +
                                    " apply=" + (request.apply ? "true" : "false") +
                                    " result=refused_parse_errors file=" + rec.path);
                }
                return f;
            }
        }
        diff += edit::unified_diff(rec.path, plan.before, plan.edits);
    }
    const std::string what = std::to_string(edits) + (edits == 1 ? " edit" : " edits") + " in " +
                             std::to_string(request.files.size()) +
                             (request.files.size() == 1 ? " file" : " files");
    if (request.apply) {
        const auto outcome = edit::replace_files(files, request.fault);
        if (outcome.written != files.size()) {
            f = unfinished(request, paths, outcome);
            if (env.host != nullptr) {
                env.host->audit("tool=" + request.tool + " target=" + request.target +
                                " apply=true result=" + f.status +
                                " written=" + std::to_string(outcome.written) + "/" +
                                std::to_string(files.size()));
            }
            return f;
        }
        f.status = "applied";
        f.summary = request.target + ": wrote " + what;
        f.next.push_back("settle {}");
    } else {
        f.status = "preview";
        f.summary = request.target + ": " + what + " planned; nothing written";
        f.next.push_back(request.apply_call);
    }
    f.body = diff;
    if (env.host != nullptr) {
        env.host->audit("tool=" + request.tool + " target=" + request.target + " apply=" +
                        (request.apply ? "true" : "false") + " result=" + f.status + " " + what);
    }
    return f;
}

} // namespace ulsp::mcp::detail
