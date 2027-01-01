// `rename` (write): which symbol its arguments name, and whether that is one a rename can be of.
// What is written then, and what stops it: rename_symbol.cpp. A file or a directory:
// rename_path.cpp.
#include "engine/index/callers.hpp"
#include "engine/mcp/code_tools.hpp"
#include "index/module_spellings.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/rename_family.hpp"
#include "mcp/tools/rename_otherwise.hpp"
#include "mcp/tools/rename_path.hpp"
#include "mcp/tools/rename_symbol.hpp"
#include "mcp/tools/stopped_move.hpp"
#include "mcp/tools/write_plan.hpp"

#include <algorithm>
#include <cctype>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::mcp {
namespace {

constexpr std::size_t max_name = 256;

bool identifier(std::string_view s) {
    if (s.empty() || (std::isdigit(static_cast<unsigned char>(s.front())) != 0)) {
        return false;
    }
    return std::all_of(s.begin(), s.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return std::isalnum(u) != 0 || c == '_' || c == '$' || u >= 0x80U;
    });
}

render::Frame rename(const ToolEnv& env, const detail::RenameParams& p) {
    if (p.apply) {
        if (auto ended = detail::end_stopped_writes(env, "rename", p.spec)) {
            return *std::move(ended);
        }
    }
    if (auto moved = detail::rename_path(env, {p.spec, p.new_name, p.apply, p.keep})) {
        return std::move(*moved);
    }
    const auto& snap = *env.snap;
    render::Frame f;
    // A type and the constructors called what it is are one symbol.
    auto named = detail::lookup(snap, p.spec, indexer::Spelling::exact);
    if (detail::asks_for_other_side(env, p.spec, named, f)) {
        return f;
    }
    std::ranges::transform(named, named.begin(),
                           [&](indexer::Row r) { return indexer::name_owner(snap, r); });
    const bool one = !named.empty() && detail::are_one(env, named, detail::rename_limit);
    const auto row = one ? std::optional(named.front()) : detail::one_to_write(env, p.spec, f);
    if (!row) {
        return f;
    }
    const auto& t = snap.symbols();
    const std::string old_name(t.name(*row));
    // A module of Elixir is called `Shop.Desk.Till`.
    const bool word = identifier(indexer::less_its_mark(old_name, p.new_name));
    if (!indexer::module_may_be_called(snap, *row, p.new_name).value_or(word) ||
        p.new_name == old_name) {
        throw BadArgument("rename", "new_name \"" + p.new_name + "\" is not a new identifier",
                          "pass a valid identifier different from \"" + old_name + "\"");
    }
    if (t.kind[*row] == analysis::graph::NodeKind::route) {
        f.status = "refused";
        f.summary = old_name + " is a route: its name is a method and a path, no identifier; "
                               "nothing was written";
        f.body = "fix: edit the path where the route is registered\n";
        return f;
    }
    if (detail::refuse_unnamed(snap, *row, f)) {
        return f;
    }
    const auto& facts = snap.files()[snap.row_file(*row)]->extracted->surface();
    if (std::ranges::binary_search(analysis::extract::titled_tests(facts), snap.row_def(*row))) {
        f.status = "refused";
        f.summary = old_name + " is a test, and its name the title it is written with, which no "
                               "code uses; nothing was written";
        f.body = "fix: edit the title where the test stands\n";
        return f;
    }
    if (old_name.ends_with('=') && identifier(old_name.substr(0, old_name.size() - 1))) {
        f.status = "refused";
        f.summary = old_name + " is what an assignment calls (`x." +
                    old_name.substr(0, old_name.size() - 1) +
                    " = 1`), which never writes that name; nothing was written";
        f.body = "fix: edit the definition and what `relations` lists as its callers\n";
        return f;
    }
    return detail::rename_symbol(env, p, *row);
}

} // namespace

ToolSpec rename_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "rename",
        .description = "Renames a symbol with every proven use of it, a method with its overrides; "
                       "or moves a file or directory (`handle`, `new_name`: paths) with every "
                       "proven import. An unproven use is listed and may stop it: `keep` leaves "
                       "it, allow_heuristic renames it. Returns the diff; writes only with "
                       "apply:true.",
        .arguments = {detail::handle_argument(), arg::required(arg::text("new_name", {}, max_name)),
                      detail::heuristic_argument("Also rename the uses not proven"),
                      detail::keep_argument(), detail::apply_argument()},
        .read_only = false,
        .destructive = true,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& request) {
                return run_tool(ctx, args, request, [&](const ToolEnv& env) {
                    detail::RenameParams p;
                    p.spec = args.text("handle");
                    p.new_name = args.text("new_name");
                    p.allow_heuristic = args.flag("allow_heuristic");
                    p.keep = detail::Keep(env.root, args.list("keep"));
                    p.apply = args.flag("apply");
                    return rename(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
