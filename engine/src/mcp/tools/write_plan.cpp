#include "mcp/tools/write_plan.hpp"

#include "analysis/parse/language_registry.hpp"
#include "engine/session/workspace_host.hpp"
#include "mcp/tools/common.hpp"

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

render::Frame commit(const ToolEnv& env, const WriteRequest& request) {
    const auto& snap = *env.snap;
    const auto& registry = analysis::parse::LanguageRegistry::builtin();
    render::Frame f;
    std::string diff;
    std::vector<std::string> after;
    std::size_t edits = 0;
    for (const auto& plan : request.files) {
        const auto& rec = *snap.files()[plan.file];
        after.push_back(edit::apply_edits(plan.before, plan.edits));
        edits += plan.edits.size();
        const auto* language = registry.find(rec.extracted->summary().language);
        if (language != nullptr) {
            const auto was = edit::syntax_error_count(*language, plan.before);
            const auto now = edit::syntax_error_count(*language, after.back());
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
        for (std::size_t i = 0; i < request.files.size(); ++i) {
            edit::atomic_write(env.root / snap.files()[request.files[i].file]->path, after[i]);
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
