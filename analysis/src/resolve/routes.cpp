// Route -> handler, for the routes no reference in them says it of.
#include "synthesize.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::RefContext;
using graph::EdgeKind;
using graph::Provenance;

Outcome Lookup::action(std::string_view controller, std::string_view action,
                       std::uint32_t enclosing) {
    if (self_.language == "elixir") {
        consult(action);
        passed_ = 2; // the connection and its parameters
        return elixir_named(std::string(controller) + "." + std::string(action), RefContext::call);
    }
    // The controller, from the root where it is written so (Ruby `::Api::Users`,
    // PHP `\App\Users`).
    const std::string_view joint = self_.language == "php" ? "\\" : "::";
    const bool rooted = controller.starts_with(joint);
    const auto path = controller.substr(rooted ? joint.size() : 0);
    const auto cut = path.rfind(joint);
    const auto name = cut == std::string_view::npos ? path : path.substr(cut + joint.size());
    consult(name);
    const auto classes =
        rooted ? qualified(cut == std::string_view::npos ? std::string_view{} : path.substr(0, cut),
                           name, RefContext::type, extract::kNone)
               : by_name(controller, RefContext::type, enclosing);
    if (!classes.found()) {
        return {};
    }
    const std::string_view method = action.empty() && self_.language == "php" ? "__invoke" : action;
    consult(method);
    std::vector<SymRef> found;
    for (const auto cls : classes.targets) {
        for (const auto m : member_of(cls, method, RefContext::call, 0)) {
            if (std::ranges::find(found, m) == found.end()) {
                found.push_back(m);
            }
        }
    }
    auto o = Outcome::of(std::move(found), classes.provenance);
    // A Ruby class of one whole name is one class, in however many files.
    if (!classes.certain() && !(rooted && self_.language == "ruby")) {
        o.demote();
    }
    return o;
}

void synthesize_routes(FileId file, const extract::FileFacts& facts, Lookup& lookup,
                       std::vector<ResolvedEdge>& out) {
    const auto& routes = *facts.routes;
    for (std::uint32_t r = 0; r < routes.size(); ++r) {
        const auto def = routes.def[r];
        if (routes.handler[r] != extract::kNone) {
            out.push_back({.from_def = def,
                           .to = {file, routes.handler[r]},
                           .kind = EdgeKind::calls,
                           .provenance = Provenance::resolved,
                           .candidates = 0});
            continue;
        }
        const auto o =
            lookup.action(facts.str(routes.controller[r]), facts.str(routes.action[r]), def);
        const auto provenance = routes.exact[r] != 0 ? o.provenance : Provenance::heuristic;
        for (const auto target : o.found() ? o.targets : std::vector<SymRef>{}) {
            out.push_back({.from_def = def,
                           .to = target,
                           .kind = o.certain() ? EdgeKind::calls : EdgeKind::calls_candidate,
                           .provenance = provenance,
                           .candidates = static_cast<std::uint16_t>(o.certain() ? 0 : o.count)});
        }
    }
}

} // namespace ulsp::analysis::resolve
