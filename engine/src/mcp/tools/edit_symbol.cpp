// `edit_symbol` (write): a symbol-addressed edit (Serena's idea, with no
// language server behind it). The handle locates the definition in the
// index; the file must still hold the indexed bytes; the result must parse
// with no more errors than before. Preview unless `apply` is true.
#include "engine/mcp/code_tools.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/write_plan.hpp"

namespace ulsp::mcp {
namespace {

struct EditParams {
    std::string spec;
    std::string op;
    std::string text;
    bool apply = false;
};

std::string with_newline(std::string text) {
    if (!text.empty() && !text.ends_with('\n')) {
        text += '\n';
    }
    return text;
}

render::Frame edit_symbol(const ToolEnv& env, const ToolContext& ctx, const EditParams& p) {
    const auto& snap = *env.snap;
    render::Frame f;
    const auto row = detail::one_symbol(snap, p.spec, "edit_symbol", f, true);
    if (!row) {
        return f;
    }
    const auto file = snap.row_file(*row);
    const auto before = detail::fresh_text(env, file, f);
    if (!before) {
        return f;
    }
    const auto& facts = snap.files()[file]->extracted->facts;
    const auto def = snap.row_def(*row);
    const auto range = facts.defs.range[def];
    const auto src = render::SourceFile::from_text(*before);
    const auto line_begin = src.line_start(range.start_line + 1);
    const auto next_line = src.line_start(range.end_line + 2);
    edit::TextEdit e;
    if (p.op == "replace_body") {
        e = {range.bytes.begin, range.bytes.end, p.text};
    } else if (p.op == "replace_signature") {
        const auto sig = facts.defs.signature[def];
        if (sig.empty()) {
            f.status = "refused";
            f.summary = "no signature is recorded for " + p.spec;
            f.next.push_back("edit_symbol with op replace_body");
            return f;
        }
        e = {sig.begin, sig.end, p.text};
    } else if (p.op == "insert_before") {
        e = {line_begin, line_begin, with_newline(p.text)};
    } else if (p.op == "insert_after") {
        const bool eof_without_newline = next_line == before->size() && !before->ends_with('\n');
        e = {next_line, next_line, (eof_without_newline ? "\n" : "") + with_newline(p.text)};
    } else { // delete: the definition's whole lines
        e = {line_begin, next_line, ""};
    }
    const auto v = indexer::view(snap, snap.row_node(*row));
    detail::WriteRequest request;
    request.tool = "edit_symbol";
    request.target = p.op + " " + v.name + " " + indexer::symbol_handle(snap, *row) + " (" +
                     v.path + ":" + std::to_string(v.line) + ")";
    request.files.push_back({file, *before, {e}});
    request.apply = p.apply;
    request.apply_call =
        "edit_symbol " +
        detail::json_args({{"handle", render::quote(indexer::symbol_handle(snap, *row))},
                           {"op", render::quote(p.op)},
                           {"text", render::quote(p.text)},
                           {"apply", "true"}});
    return detail::commit(env, ctx, request);
}

} // namespace

ToolSpec edit_symbol_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "edit_symbol",
        .description =
            "Edits one symbol addressed by #handle: replace_body (the whole definition), "
            "replace_signature, insert_before, insert_after, delete. Without apply:true it "
            "only returns the diff and writes nothing. An edit that would add parse errors "
            "is refused and the file is left untouched; so is a file changed since indexing.",
        .input_schema =
            R"j({"type":"object","properties":{)j"
            R"j("handle":{"type":"string","description":"#handle (or an unambiguous name)"},)j"
            R"j("op":{"type":"string","enum":["replace_body","replace_signature","insert_before","insert_after","delete"]},)j"
            R"j("text":{"type":"string","maxLength":1000000,"description":"New text; not used by delete"},)j"
            R"j("apply":{"type":"boolean","description":"Write the change (default false: preview only)"},)j"
            R"j("projectPath":{"type":"string"}},)j"
            R"j("required":["handle","op"],"additionalProperties":false})j",
        .read_only = false,
        .destructive = true,
        .handler =
            [ctx](const rpc::JsonValue& arguments, rpc::RequestContext& request) {
                return run_tool(ctx, request, [&](const ToolEnv& env) {
                    const ToolArgs args(arguments, "edit_symbol",
                                        {"handle", "op", "text", "apply"});
                    EditParams p;
                    p.spec = args.require_string("handle", 1000);
                    p.op = args.choice("op",
                                       {"replace_body", "replace_signature", "insert_before",
                                        "insert_after", "delete"},
                                       "");
                    if (p.op.empty()) {
                        args.fail("'op' is required",
                                  "pass one of replace_body, replace_signature, insert_before, "
                                  "insert_after, delete");
                    }
                    constexpr std::size_t max_text = 1'000'000;
                    p.text = args.string("text", max_text).value_or("");
                    if (p.op != "delete" && !args.has("text")) {
                        args.fail("'text' is required for " + p.op, "pass the new text");
                    }
                    p.apply = args.boolean("apply", false);
                    return edit_symbol(env, ctx, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
