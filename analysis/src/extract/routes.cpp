#include "routes.hpp"

#include "collector_nodes.hpp"
#include "def_attributes.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <tuple>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

/// Prefixes of prefixes (`v1 := api.Group("/v1")`), and no cycle.
constexpr int kMostRouters = 8;

std::uint32_t width(Span s) {
    return s.end - s.begin;
}

/// ASP.NET: `api/[controller]` on `UsersController` is `api/Users`.
void fill_token(std::string& path, std::string_view token, std::string_view name) {
    if (const auto at = path.find(token); at != std::string::npos) {
        path.replace(at, token.size(), name);
    }
}

} // namespace

std::string_view Routes::text(TSNode node) const {
    return ts_node_is_null(node) ? std::string_view{} : parse::node_text(node, source_);
}

std::string Routes::literal(TSNode node) const {
    return std::string(unquote(text(node)));
}

/// The words in lists of them: `[:index, :show]`, `['index', 'show']`, `%i[index show]`.
std::vector<std::string> Routes::words(std::span<const TSNode> lists) const {
    std::vector<std::string> out;
    for (const auto list : lists) {
        std::string word;
        for (const char c : std::string(text(list)) + " ") {
            if (std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_') {
                word += c;
            } else if (!word.empty()) {
                out.push_back(std::exchange(word, {}));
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
        } else if (part == "path" || part == "path.whole") {
            route.paths.push_back(c.node);
            route.whole = part == "path.whole";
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
    if (is_prefix) {
        prefix.path = route.paths.empty() ? TSNode{} : route.paths.front();
        prefix.on = route.on;
        prefix.controller = route.controller;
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

/// What goes before the paths registered on the router called `name` at byte
/// `at`: where it was made, and where this file mounts it.
std::string Routes::router_prefix(std::string_view name, std::uint32_t at, int depth) const {
    if (name.empty() || depth == kMostRouters) {
        return {};
    }
    const RawPrefix* made = nullptr; // the last before `at`: a name is used again
    const RawPrefix* mounted = nullptr;
    bool twice = false;
    for (const auto& p : prefixes_) {
        if (text(p.binds) == name && ts_node_start_byte(p.region) < at) {
            made =
                made == nullptr || ts_node_start_byte(p.region) > ts_node_start_byte(made->region)
                    ? &p
                    : made;
        }
        if (text(p.mounts) == name) {
            twice = twice || mounted != nullptr;
            mounted = &p;
        }
    }
    std::string out = made == nullptr ? std::string{} : literal(made->path);
    if (made != nullptr && !ts_node_is_null(made->on) && text(made->on) != name) {
        const auto outer =
            router_prefix(text(made->on), ts_node_start_byte(made->region), depth + 1);
        out = outer.empty() ? out : join_paths(outer, out);
    }
    if (mounted != nullptr && !twice) { // mounted in two places: it has no one path
        auto outer = literal(mounted->path);
        if (!ts_node_is_null(mounted->on) && text(mounted->on) != name) {
            const auto above =
                router_prefix(text(mounted->on), ts_node_start_byte(mounted->region), depth + 1);
            outer = above.empty() ? outer : join_paths(above, outer);
        }
        out = out.empty() ? outer : join_paths(outer, out);
    }
    return out;
}

std::string Routes::prefix_of(const RawRoute& route) const {
    struct Around {
        Span region;
        std::string path;
    };

    std::vector<Around> around;
    for (std::size_t i = 0; i < prefixes_.size(); ++i) {
        const auto& p = prefixes_[i];
        const bool named = !ts_node_is_null(p.binds) || !ts_node_is_null(p.mounts);
        const auto region = named ? mounted_[i] : span_of(p.region);
        // `@RequestMapping({"/a", "/b"})`: two paths for one region, shown by the first.
        const bool again =
            std::ranges::any_of(around, [&](const Around& a) { return a.region == region; });
        if (region.empty() || !contains(region, route.node) || ts_node_is_null(p.path) || again) {
            continue;
        }
        auto path = literal(p.path);
        if (path.find('[') != std::string::npos) {
            constexpr std::string_view field = "name";
            auto name = text(ts_node_child_by_field_name(p.region, field.data(),
                                                         static_cast<std::uint32_t>(field.size())));
            if (constexpr std::string_view ending = "Controller"; name.ends_with(ending)) {
                name.remove_suffix(ending.size());
            }
            fill_token(path, "[controller]", name);
        }
        around.push_back({region, std::move(path)});
    }
    std::ranges::sort(around, std::ranges::greater{},
                      [](const Around& a) { return width(a.region); });
    std::string out;
    for (const auto& a : around) {
        out = out.empty() ? a.path : join_paths(out, a.path);
    }
    const auto own = router_prefix(text(route.on), ts_node_start_byte(route.node), 0);
    return out.empty() ? own : own.empty() ? out : join_paths(out, own);
}

void Routes::name_controller(const RawRoute& route, ServedPath& out) const {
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
    for (const auto& p : prefixes_) {
        if ((!ts_node_is_null(p.module) || !ts_node_is_null(p.controller)) &&
            contains(span_of(p.region), route.node)) {
            around.push_back(&p);
        }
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

void Routes::serve(RawRoute& route) const {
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
    const auto before = route.whole ? std::string{} : prefix_of(route);
    if (route.paths.empty() && before.empty() && route.handlers.empty()) {
        return; // `get { ... }` under no path: not known to be a route
    }
    std::vector<std::string> paths;
    paths.reserve(route.paths.size() + 1);
    for (const auto node : route.paths) {
        paths.push_back(literal(node));
    }
    if (paths.empty()) {
        paths.emplace_back();
    }
    for (auto& path : paths) {
        ServedPath one{.method = methods, .path = {}, .controller = {}, .action = {}};
        // Go 1.22: `GET /users/{id}` is the pattern.
        if (const auto space = path.find(' ');
            space != std::string::npos && http_method(path.substr(0, space)) != "ANY") {
            one.method = path.substr(0, space);
            path.erase(0, path.find_first_not_of(' ', space));
        }
        if (path.starts_with("~/")) { // ASP.NET: from the root
            path.erase(0, 1);
        }
        one.path = join_paths(before, path);
        if (route.resources.empty()) {
            name_controller(route, one);
            route.served.push_back(std::move(one));
            continue;
        }
        for (auto& r :
             resource_routes(route.resources, one.path, words(route.only), words(route.except))) {
            name_controller(route, r);
            route.served.push_back(std::move(r));
        }
    }
}

std::vector<RawRoute> Routes::compose_all() && {
    merge();
    for (auto& r : routes_) {
        if (r.served.empty()) {
            serve(r);
        }
    }
    std::erase_if(routes_, [](const RawRoute& r) { return r.served.empty(); });
    return std::move(routes_);
}

} // namespace ulsp::analysis::extract::detail
