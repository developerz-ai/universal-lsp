#include "routes.hpp"

#include "analysis/parse/ts_handles.hpp"
#include "collector_nodes.hpp"
#include "def_attributes.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

std::uint32_t width(Span s) {
    return s.end - s.begin;
}

/// The paths one route may be served under, its prefixes multiplied: each
/// region's alternatives times the next's. Bounded, what a file gives grows
/// with its lines; the combinations past the bound give no route.
constexpr std::size_t kMostPrefixes = 16;

/// ASP.NET: `api/[controller]` on `UsersController` is `api/Users`; `[action]`
/// on `List()` is `List`.
void fill_token(std::string& path, std::string_view token, std::string_view name) {
    for (auto at = path.find(token); at != std::string::npos; at = path.find(token, at)) {
        path.replace(at, token.size(), name);
        at += name.size();
    }
}

} // namespace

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
            route.whole = part == "path.whole";
            route.pieces = route.pieces || part == "path.piece";
        } else if (part == "method") {
            route.methods.push_back(c.node);
        } else if (part == "handler") {
            route.handlers.push_back(c.node);
        } else if (part == "on") {
            route.on = c.node;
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
        } else if (part == "module") {
            prefix.module = c.node;
        } else if (part == "rails") {
            std::ranges::move(rails_routes(c.node, source_), std::back_inserter(routes_));
            return;
        }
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

/// One route for each place, with what every match says of it.
void Routes::merge() {
    const auto place = [](const RawRoute& r) {
        return std::pair{ts_node_start_byte(r.node), ~ts_node_end_byte(r.node)};
    };
    std::ranges::stable_sort(routes_, {}, place);
    std::vector<RawRoute> out;
    const auto add_nodes = [](std::vector<TSNode>& to, const std::vector<TSNode>& more) {
        for (const auto node : more) {
            if (std::ranges::none_of(to, [&](TSNode n) { return ts_node_eq(n, node); })) {
                to.push_back(node);
            }
        }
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
    routes_ = std::move(out);
}

std::string Routes::prefix_path(const RawPrefix& p) const {
    auto path = literal(p.path);
    if (p.tokens) {
        constexpr std::string_view field = "name";
        auto name = text(ts_node_child_by_field_name(p.region, field.data(),
                                                     static_cast<std::uint32_t>(field.size())));
        if (constexpr std::string_view ending = "Controller"; name.ends_with(ending)) {
            name.remove_suffix(ending.size());
        }
        fill_token(path, "[controller]", name);
    }
    return path;
}

void Routes::group_prefixes(std::span<const Span> regions) {
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::uint32_t> by_region;
    std::vector<std::set<std::string>> seen;
    group_of_.assign(prefixes_.size(), kNoGroup);
    for (std::size_t i = 0; i < prefixes_.size(); ++i) {
        if (ts_node_is_null(prefixes_[i].path)) {
            continue;
        }
        const auto [at, added] = by_region.try_emplace({regions[i].begin, regions[i].end},
                                                       static_cast<std::uint32_t>(groups_.size()));
        if (added) {
            groups_.push_back({regions[i], {}});
            seen.emplace_back();
        }
        auto path = prefix_path(prefixes_[i]);
        if (seen[at->second].insert(path).second) {
            groups_[at->second].paths.push_back(std::move(path));
        }
        group_of_[i] = at->second;
    }
}

std::vector<std::string> Routes::prefixes_of(const RawRoute& route,
                                             std::span<const std::uint32_t> holding) const {
    std::vector<std::uint32_t> around;
    for (const auto i : holding) {
        if (group_of_[i] != kNoGroup) {
            around.push_back(group_of_[i]);
        }
    }
    std::ranges::sort(around);
    const auto [first, last] = std::ranges::unique(around);
    around.erase(first, last);
    std::ranges::sort(around, std::ranges::greater{},
                      [&](std::uint32_t g) { return width(groups_[g].region); });
    std::vector<std::string> out{std::string{}};
    for (const auto g : around) {
        std::vector<std::string> longer;
        for (const auto& before : out) {
            for (const auto& path : groups_[g].paths) {
                if (longer.size() < kMostPrefixes) {
                    longer.push_back(before.empty() ? path : join_paths(before, path));
                }
            }
        }
        out = std::move(longer);
    }
    const auto own = router_prefix(route.on, ts_node_start_byte(route.node), false, 0);
    for (auto& before : out) {
        before = before.empty() ? own : own.empty() ? before : join_paths(before, own);
    }
    return out;
}

void Routes::name_controller(const RawRoute& route, std::span<const std::uint32_t> named,
                             ServedPath& out) const {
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
        } else if (!ts_node_is_null(p->controller) && out.controller.empty() &&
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
                   std::span<const std::uint32_t> named) const {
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
    const auto befores =
        route.whole ? std::vector<std::string>{std::string{}} : prefixes_of(route, around);
    const bool prefixed = std::ranges::any_of(befores, [](const auto& b) { return !b.empty(); });
    if (route.paths.empty() && !prefixed && route.handlers.empty()) {
        return; // `get { ... }` under no path: not known to be a route
    }
    std::vector<std::string> paths;
    paths.reserve(route.paths.size() + 1);
    if (route.pieces) { // Vapor's app.get("users", ":id"): one path
        std::ranges::sort(route.paths, {}, [](TSNode n) { return ts_node_start_byte(n); });
    }
    for (const auto node : route.paths) {
        paths.push_back(literal(node));
    }
    if (route.pieces && !paths.empty()) {
        std::string one;
        for (const auto& piece : paths) {
            one = join_paths(one, piece);
        }
        paths = {std::move(one)};
    }
    if (paths.empty()) {
        paths.emplace_back();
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
    for (auto& written : paths) {
        auto method = methods;
        // Go 1.22: `GET /users/{id}`, `PROPFIND /dav`: a pattern's method is
        // whatever stands before its first space or tab, as ServeMux reads it;
        // a path (`/a b`, Gin's) has none.
        if (const auto gap = written.find_first_of(" \t");
            route.servemux && gap != std::string::npos && written.find('/') > gap) {
            method = written.substr(0, gap);
            written.erase(0, written.find_first_not_of(" \t", gap));
        }
        if (written.starts_with("~/")) { // ASP.NET: from the root
            written.erase(0, 1);
        }
        // A whole path is as written: a ServeMux host (`api.example.com/x`) gets no `/`.
        for (const auto& before : befores) {
            serve_at(route, named, method, route.whole ? written : join_paths(before, written),
                     action);
        }
    }
}

void Routes::serve_at(RawRoute& route, std::span<const std::uint32_t> named,
                      const std::string& method, std::string path, std::string_view action) const {
    if (!action.empty()) {
        fill_token(path, "[action]", action);
    }
    ServedPath one{.method = method, .path = std::move(path), .controller = {}, .action = {}};
    if (route.resources.empty()) {
        name_controller(route, named, one);
        route.served.push_back(std::move(one));
        return;
    }
    // `->only([])`: none. Absent: all of them.
    const auto only = words(route.only);
    const auto listed = route.only.empty() ? std::nullopt : std::optional(std::span(only));
    for (auto& r :
         resource_routes(route.resources, one.path, std::nullopt, listed, words(route.except))) {
        name_controller(route, named, r);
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
        regions[i] = named ? mounted_[i] : span_of(p.region);
        if (!ts_node_is_null(p.module) || !ts_node_is_null(p.controller)) {
            naming[i] = span_of(p.region);
        }
    }
    group_prefixes(regions);
    const auto around = holders(regions);
    const auto named = holders(naming);
    for (std::size_t r = 0; r < routes_.size(); ++r) {
        if (routes_[r].served.empty()) {
            serve(routes_[r], around[r], named[r]);
        }
    }
    std::erase_if(routes_, [](const RawRoute& r) { return r.served.empty(); });
    return std::move(routes_);
}

} // namespace ulsp::analysis::extract::detail
