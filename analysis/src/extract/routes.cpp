#include "routes.hpp"

#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "collector_nodes.hpp"
#include "def_attributes.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <ranges>
#include <set>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

std::uint32_t width(Span s) {
    return s.end - s.begin;
}

} // namespace

void fill_token(std::string& path, std::string_view token, std::string_view name) {
    for (auto at = path.find(token); at != std::string::npos; at = path.find(token, at)) {
        path.replace(at, token.size(), name);
        at += name.size();
    }
}

std::string_view Routes::text(TSNode node) const {
    return ts_node_is_null(node) ? std::string_view{} : parse::node_text(node, source_);
}

std::string Routes::literal(TSNode node) const {
    return std::string(unquote(text(node)));
}

/// The words in lists of them, `[:index, :show]`, `['index', 'show']`,
/// `%i[index show]`: from the leaves of their syntax, comments left out.
std::vector<std::string> Routes::words(std::span<const TSNode> lists) const {
    std::vector<std::string> out;
    const auto split = [&](std::string_view leaf) {
        std::string word;
        for (const char c : leaf) {
            if (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_') {
                word += c;
            } else if (!word.empty()) {
                out.push_back(std::exchange(word, {}));
            }
        }
        if (!word.empty()) {
            out.push_back(std::move(word));
        }
    };
    for (const auto list : lists) {
        parse::TreeCursor cursor(list);
        for (bool more = true; more;) {
            const auto node = cursor.node();
            const bool comment = ts_node_is_extra(node);
            if (!comment && ts_tree_cursor_goto_first_child(cursor.get())) {
                continue;
            }
            if (!comment) {
                split(text(node));
            }
            while (!(more = ts_tree_cursor_goto_next_sibling(cursor.get())) &&
                   ts_tree_cursor_goto_parent(cursor.get())) {
            }
        }
    }
    return out;
}

void Routes::add(const parse::CompiledQuery& query, const parse::Match& match) {
    RawRoute route;
    RawPrefix prefix;
    TSNode made{};
    bool is_prefix = false;
    for (const auto& c : match.captures) {
        const auto name = query.capture_name(c.id);
        if (name == "definition.route") {
            route.node = c.node;
            route.declared = true;
            continue;
        }
        if (!name.starts_with("route.")) {
            continue;
        }
        const auto part = name.substr(6);
        if (part == "part") {
            route.node = c.node;
        } else if (part == "path" || part == "path.whole" || part == "path.piece") {
            route.paths.push_back(c.node);
            if (part == "path.whole") {
                route.whole_paths.push_back(c.node);
            }
            route.pieces = route.pieces || part == "path.piece";
        } else if (part == "method") {
            route.methods.push_back(c.node);
        } else if (part == "handler") {
            route.handlers.push_back(c.node);
        } else if (part == "on") {
            route.on = c.node;
        } else if (part == "router") {
            made = c.node;
        } else if (part == "block") {
            route.block = c.node;
        } else if (part == "controller") {
            route.controller = c.node;
        } else if (part == "action") {
            route.action = c.node;
        } else if (part == "only") {
            route.only.push_back(c.node);
        } else if (part == "except") {
            route.except.push_back(c.node);
        } else if (part == "prefix") {
            prefix.region = c.node;
            is_prefix = true;
        } else if (part == "binds") {
            prefix.binds = c.node;
        } else if (part == "mounts") {
            prefix.mounts = c.node;
        } else if (part == "chain") {
            prefix.region = c.node;
            prefix.chain = true;
            is_prefix = true;
        } else if (part == "module") {
            prefix.module = c.node;
        } else if (part == "rails") {
            std::ranges::move(rails_routes(c.node, source_, partial_), std::back_inserter(routes_));
            return;
        }
    }
    if (!ts_node_is_null(made)) {
        const auto at = ts_node_start_byte(made);
        const auto first = made_in_.try_emplace({route.block.id, text(made)}, at).first;
        first->second = std::min(first->second, at);
        return;
    }
    const bool tokens = query.property(match.pattern, "route.tokens").has_value();
    if (is_prefix) {
        prefix.path = route.paths.empty() ? TSNode{} : route.paths.front();
        prefix.on = route.on;
        prefix.controller = route.controller;
        prefix.tokens = tokens;
        prefixes_.push_back(prefix);
        return;
    }
    if (ts_node_is_null(route.node)) {
        return;
    }
    const auto set = [&](std::string_view key) {
        return std::string(query.property(match.pattern, key).value_or(std::string_view{}));
    };
    route.method = set("route.method");
    route.resources = set("route.resources");
    route.servemux = query.property(match.pattern, "route.servemux").has_value();
    route.tokens = tokens;
    routes_.push_back(std::move(route));
}

bool Routes::on_made_router(const RawRoute& route) const {
    const auto made = made_in_.find({route.block.id, text(route.on)});
    return made != made_in_.end() && made->second < ts_node_start_byte(route.node);
}

/// One route for each place, with what every match says of it.
void Routes::merge() {
    std::erase_if(routes_, [this](const RawRoute& r) {
        return !ts_node_is_null(r.block) && !on_made_router(r);
    });
    const auto place = [](const RawRoute& r) {
        return std::pair{ts_node_start_byte(r.node), ~ts_node_end_byte(r.node)};
    };
    std::ranges::stable_sort(routes_, {}, place);
    std::vector<RawRoute> out;
    // Appended as they come, each list made distinct once at the end: one pass,
    // however many paths one annotation lists.
    const auto add_nodes = [](std::vector<TSNode>& to, const std::vector<TSNode>& more) {
        to.insert(to.end(), more.begin(), more.end());
    };
    const auto distinct = [](std::vector<TSNode>& nodes) {
        std::unordered_set<const void*> seen;
        std::erase_if(nodes, [&](TSNode n) { return !seen.insert(n.id).second; });
    };
    for (auto& r : routes_) {
        if (out.empty() || !ts_node_eq(out.back().node, r.node) || !r.served.empty()) {
            out.push_back(std::move(r));
            continue;
        }
        auto& to = out.back();
        add_nodes(to.paths, r.paths);
        add_nodes(to.methods, r.methods);
        add_nodes(to.only, r.only);
        add_nodes(to.except, r.except);
        add_nodes(to.handlers, r.handlers);
        add_nodes(to.whole_paths, r.whole_paths);
        to.declared = to.declared || r.declared;
        to.whole = to.whole || r.whole;
        to.pieces = to.pieces || r.pieces;
        to.servemux = to.servemux || r.servemux;
        to.tokens = to.tokens || r.tokens;
        to.method = to.method.empty() ? r.method : to.method;
        to.resources = to.resources.empty() ? r.resources : to.resources;
        for (const auto& [mine, theirs] :
             {std::pair{&to.on, r.on}, std::pair{&to.controller, r.controller},
              std::pair{&to.action, r.action}}) {
            *mine = ts_node_is_null(*mine) ? theirs : *mine;
        }
    }
    std::erase_if(out, [](const RawRoute& r) { return !r.declared; });
    // ASP.NET: a [Route] alone on an action serves every method; beside a verb
    // attribute it is that verb's path, read as a part of it, not a route.
    // Decided by the attributes, never by text in the action's body.
    std::unordered_set<const void*> verbed;
    for (const auto& r : out) {
        if (r.tokens && !r.methods.empty()) {
            for (const auto h : r.handlers) {
                verbed.insert(h.id);
            }
        }
    }
    std::erase_if(out, [&](const RawRoute& r) {
        return r.tokens && r.methods.empty() && r.method.empty() &&
               std::ranges::any_of(r.handlers, [&](TSNode h) { return verbed.contains(h.id); });
    });
    for (auto& r : out) {
        for (auto* nodes :
             {&r.paths, &r.methods, &r.only, &r.except, &r.handlers, &r.whole_paths}) {
            distinct(*nodes);
        }
    }
    routes_ = std::move(out);
}

void Routes::name_controller(const RawRoute& route, std::span<const std::uint32_t> named,
                             ServedPath& out, bool scoped) const {
    out.controller = literal(route.controller);
    if (out.action.empty()) {
        out.action = literal(route.action);
    }
    if (out.action.starts_with(':')) {
        out.action.erase(0, 1);
    }
    out.exact = !out.controller.empty();
    if (const auto at = out.action.find('@'); at != std::string::npos) {
        out.controller = out.action.substr(0, at); // Laravel 'UserController@show'
        out.action.erase(0, at + 1);
    }
    // The scopes around it, innermost first.
    std::vector<const RawPrefix*> around;
    for (const auto i : named) {
        around.push_back(&prefixes_[i]);
    }
    std::ranges::sort(around, {}, [](const RawPrefix* p) { return width(span_of(p->region)); });
    for (const auto* p : around) {
        if (!ts_node_is_null(p->module) && !out.controller.empty()) {
            out.controller = std::string(text(p->module)) + "." + out.controller;
        } else if (scoped && !ts_node_is_null(p->controller) && out.controller.empty() &&
                   !out.action.empty()) {
            out.controller = literal(p->controller);
            out.exact = true;
        }
    }
    if (out.controller.empty()) {
        out.action.clear();
    }
}

void Routes::serve(RawRoute& route, std::span<const std::uint32_t> around,
                   std::span<const std::uint32_t> named) {
    std::string methods;
    for (const auto node : route.methods) {
        const auto method = http_method(text(node));
        if (method != "ANY" && methods.find(method) == std::string::npos) {
            methods += (methods.empty() ? "" : "|") + method;
        }
    }
    if (methods.empty()) { // `HandleFunc`, `route`, `all`
        methods = route.method.empty() ? "ANY" : route.method;
    }

    // A whole path is as written: a ServeMux host (`api.example.com/x`) gets no
    // `/`, an ASP.NET `/abs` none of the prefixes around. Per path.
    struct Written {
        std::string path;
        bool whole = false;
    };

    std::vector<Written> paths;
    paths.reserve(route.paths.size() + 1);
    if (route.pieces) { // Vapor's app.get("users", ":id"): one path
        std::ranges::sort(route.paths, {}, [](TSNode n) { return ts_node_start_byte(n); });
    }
    for (const auto node : route.paths) {
        const bool whole = route.whole || std::ranges::any_of(route.whole_paths, [&](TSNode w) {
                               return ts_node_eq(w, node);
                           });
        paths.push_back({literal(node), whole});
    }
    if (route.pieces && !paths.empty()) {
        std::string one;
        for (const auto& piece : paths) {
            one = join_paths(one, piece.path);
        }
        paths = {{std::move(one), false}};
    }
    if (paths.empty()) {
        paths.push_back({{}, route.whole});
    }
    const bool any_prefixed = std::ranges::any_of(paths, [](const Written& w) { return !w.whole; });
    const auto befores =
        any_prefixed ? prefixes_of(route, around) : std::vector<std::string>{std::string{}};
    const bool prefixed = std::ranges::any_of(befores, [](const auto& b) { return !b.empty(); });
    if (route.paths.empty() && !prefixed && route.handlers.empty()) {
        return; // `get { ... }` under no path: not known to be a route
    }
    // ASP.NET's `[action]`: the name of the action the route decorates.
    std::string_view action;
    for (const auto handler : route.tokens ? std::span(route.handlers) : std::span<TSNode>{}) {
        constexpr std::string_view field = "name";
        const auto name = ts_node_child_by_field_name(handler, field.data(),
                                                      static_cast<std::uint32_t>(field.size()));
        if (!ts_node_is_null(name)) {
            action = text(name);
            break;
        }
    }
    for (auto& [written, whole] : paths) {
        auto method = methods;
        // Go 1.22: `GET /users/{id}`, `PROPFIND /dav`: a pattern's method is
        // whatever stands before its first space or tab, as ServeMux reads it;
        // a path (`/a b`, Gin's) has none.
        if (const auto gap = written.find_first_of(" \t");
            route.servemux && gap != std::string::npos && written.find('/') > gap) {
            method = written.substr(0, gap);
            written.erase(0, written.find_first_not_of(" \t", gap));
        }
        if (route.tokens && written.starts_with("~/")) { // ASP.NET: from the root
            written.erase(0, 1);
        }
        for (const auto& before : whole ? std::vector<std::string>{std::string{}} : befores) {
            // Measured before it is built: a 100 KiB prefix makes no 100 KiB path.
            if (before.size() + written.size() + 1 > kLongestRoutePath) {
                partial_ = true;
                continue;
            }
            serve_at(route, named, method, whole ? written : join_paths(before, written), action);
        }
    }
}

std::optional<std::string_view> Routes::controller_token(const RawRoute& route) const {
    for (const auto handler : route.handlers) {
        for (auto at = parse::parent_of(handler); !ts_node_is_null(at); at = parse::parent_of(at)) {
            if (std::string_view(ts_node_type(at)) != "class_declaration") {
                continue;
            }
            constexpr std::string_view field = "name";
            auto name = text(ts_node_child_by_field_name(at, field.data(),
                                                         static_cast<std::uint32_t>(field.size())));
            if (constexpr std::string_view ending = "Controller"; name.ends_with(ending)) {
                name.remove_suffix(ending.size());
            }
            return name;
        }
    }
    return std::nullopt;
}

bool Routes::spend(std::size_t bytes) {
    if (route_bytes_ + bytes > kMostRouteBytes) {
        partial_ = true;
        return false;
    }
    route_bytes_ += bytes;
    return true;
}

void Routes::serve_at(RawRoute& route, std::span<const std::uint32_t> named,
                      const std::string& method, std::string path, std::string_view action) {
    if (!action.empty()) {
        fill_token(path, "[action]", action);
    }
    if (route.tokens && path.find("[controller]") != std::string::npos) {
        if (const auto name = controller_token(route)) { // the action's own template
            fill_token(path, "[controller]", *name);
        }
    }
    if (path.size() + 1 > kLongestRoutePath) { // its tokens filled, it grew past it
        partial_ = true;
        return;
    }
    ServedPath one{.method = method, .path = std::move(path), .controller = {}, .action = {}};
    if (route.resources.empty()) {
        if (spend(one.method.size() + 1 + one.path.size())) {
            name_controller(route, named, one, true);
            route.served.push_back(std::move(one));
        }
        return;
    }
    // `->only([])`: none. Absent: all of them.
    const auto only = words(route.only);
    const auto listed = route.only.empty() ? std::nullopt : std::optional(std::span(only));
    for (auto& r :
         resource_routes(route.resources, one.path, std::nullopt, listed, words(route.except))) {
        if (!spend(r.method.size() + 1 + r.path.size())) {
            return;
        }
        // A resource names its own controller: a group's (Laravel's
        // Route::controller) is not it, read or not.
        name_controller(route, named, r, false);
        r.exact = false; // the source names the controller; its actions, the convention
        route.served.push_back(std::move(r));
    }
}

std::vector<RawRoute> Routes::compose_all() && {
    merge();
    index_routers();
    // Where each prefix holds routes, and where each that names a controller does.
    std::vector<Span> regions(prefixes_.size());
    std::vector<Span> naming(prefixes_.size());
    for (std::size_t i = 0; i < prefixes_.size(); ++i) {
        const auto& p = prefixes_[i];
        const bool named = !ts_node_is_null(p.binds) || !ts_node_is_null(p.mounts);
        regions[i] = p.chain ? Span{} : named ? mounted_[i] : span_of(p.region);
        if (!ts_node_is_null(p.module) || !ts_node_is_null(p.controller)) {
            naming[i] = span_of(p.region);
        }
    }
    group_prefixes(regions);
    for (const auto& p : prefixes_) {
        if (p.chain && !ts_node_is_null(p.path)) {
            chains_.emplace(p.region.id, &p);
        }
    }
    // One holder per group, not per prefix: N paths of one region over N
    // routes are N entries, not N².
    std::vector<Span> held(groups_.size());
    std::ranges::transform(groups_, held.begin(), &PrefixGroup::region);
    const auto around = holders(held);
    const auto named = holders(naming);
    for (std::size_t r = 0; r < routes_.size(); ++r) {
        if (routes_[r].served.empty()) {
            serve(routes_[r], around[r], named[r]);
        } else { // built whole (Rails): the same bounds
            std::erase_if(routes_[r].served, [&](const ServedPath& one) {
                if (one.path.size() + 1 > kLongestRoutePath) {
                    partial_ = true;
                    return true;
                }
                return !spend(one.method.size() + 1 + one.path.size());
            });
        }
    }
    std::erase_if(routes_, [](const RawRoute& r) { return r.served.empty(); });
    return std::move(routes_);
}

} // namespace ulsp::analysis::extract::detail
