// Rails' `routes.draw do ... end`: what its nested `namespace`, `scope` and
// `resources` make of each line, by Rails' own rules. A line it does not read
// (`mount`, `devise_for`, `concern`, a path built at run time) gives no route.
#include "analysis/parse/parent_cache.hpp"
#include "def_attributes.hpp"
#include "routes.hpp"

#include <algorithm>
#include <cctype>
#include <optional>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

constexpr int kDeepest = 64;

/// `admin/user_profiles` as `Admin::UserProfiles`.
std::string class_path(std::string_view name) {
    std::string out;
    bool start = true;
    for (const char c : name) {
        if (c == '/') {
            out += "::";
            start = true;
        } else if (c == '_') {
            start = true;
        } else {
            out += start ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : c;
            start = false;
        }
    }
    return out;
}

/// Where a line is written.
struct Scope {
    std::string path;
    std::string module;     // `api/v1`
    std::string controller; // of a `resources`, or `controller :x do`
    std::string member;     // the path of one of them, in a `resources`
    std::string nested;     // the path of what belongs to one of them
};

class Reader {
public:
    explicit Reader(std::string_view source) : source_(source) {}

    void block(TSNode node, const Scope& in, int depth) {
        if (ts_node_is_null(node) || depth > kDeepest) {
            return;
        }
        for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
            const auto child = ts_node_named_child(node, i);
            if (type(child) == "call") {
                call(child, in, depth + 1);
            } else if (type(child) != "identifier") {
                block(child, in, depth + 1); // `if Rails.env.development?`
            }
        }
    }

    std::vector<RawRoute> take() { return std::move(out_); }

private:
    static std::string_view type(TSNode node) { return ts_node_type(node); }

    static TSNode field(TSNode node, std::string_view name) {
        return ts_node_child_by_field_name(node, name.data(),
                                           static_cast<std::uint32_t>(name.size()));
    }

    std::string_view text(TSNode node) const {
        return ts_node_is_null(node) ? std::string_view{} : parse::node_text(node, source_);
    }

    /// `:users`, `"users"`; nullopt for what only running it tells.
    std::optional<std::string> word(TSNode node) const {
        if (ts_node_is_null(node)) {
            return std::nullopt;
        }
        if (type(node) == "simple_symbol") {
            return std::string(text(node).substr(1));
        }
        if (type(node) == "string" && text(node).find("#{") == std::string_view::npos) {
            return std::string(unquote(text(node)));
        }
        return std::nullopt;
    }

    std::vector<std::string> words(TSNode list) const {
        std::vector<std::string> out;
        if (auto one = word(list)) {
            out.push_back(std::move(*one));
        } else if (!ts_node_is_null(list)) {
            for (std::uint32_t i = 0; i < ts_node_named_child_count(list); ++i) {
                const auto item = ts_node_named_child(list, i);
                if (auto each = word(item)) {
                    out.push_back(std::move(*each));
                } else if (type(item).starts_with("bare_")) { // `%i[index show]`
                    out.emplace_back(text(item));
                }
            }
        }
        return out;
    }

    /// A call's arguments: the plain ones, and the options.
    struct Arguments {
        std::vector<TSNode> plain;
        std::vector<std::pair<TSNode, TSNode>> pairs;
    };

    Arguments arguments(TSNode call) const {
        Arguments out;
        const auto list = field(call, "arguments");
        const auto count = ts_node_is_null(list) ? 0 : ts_node_named_child_count(list);
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto node = ts_node_named_child(list, i);
            if (type(node) == "pair") {
                out.pairs.emplace_back(field(node, "key"), field(node, "value"));
            } else {
                out.plain.push_back(node);
            }
        }
        return out;
    }

    TSNode option(const Arguments& args, std::string_view name) const {
        for (const auto& [key, value] : args.pairs) {
            auto spelled = text(key);
            if (spelled.starts_with(':')) {
                spelled.remove_prefix(1);
            }
            if (spelled == name && type(key) != "string") {
                return value;
            }
        }
        return {};
    }

    static std::string under(const std::string& module, const std::string& name) {
        return module.empty() || name.empty() ? module + name : module + "/" + name;
    }

    void serve(TSNode call, TSNode named, ServedPath one, const Scope& in,
               const std::string& controller) {
        if (!one.action.empty() && !controller.empty()) {
            std::ranges::replace(one.action, '-', '_');
            one.controller = "::" + class_path(under(in.module, controller)) + "Controller";
        } else {
            one.action.clear();
        }
        const auto list = field(call, "arguments");
        RawRoute route;
        route.node = ts_node_is_null(list) ? call : list;
        route.declared = true;
        route.whole = true;
        if (!ts_node_is_null(named)) {
            route.paths.push_back(named);
        }
        // `resources :a, :b` and its seven routes are one place.
        if (!out_.empty() && ts_node_eq(out_.back().node, route.node)) {
            out_.back().served.push_back(std::move(one));
            return;
        }
        route.served.push_back(std::move(one));
        out_.push_back(std::move(route));
    }

    void call(TSNode node, const Scope& in, int depth) {
        const auto name = text(field(node, "method"));
        const auto args = arguments(node);
        const auto body = field(node, "block");
        if (!ts_node_is_null(field(node, "receiver"))) {
            return; // `Sidekiq::Web.use ...`
        }
        if (name == "get" || name == "post" || name == "put" || name == "patch" ||
            name == "delete" || name == "match") {
            verb(node, name, args, in);
        } else if (name == "root") {
            auto to = option(args, "to");
            to = ts_node_is_null(to) && !args.plain.empty() ? args.plain.front() : to;
            if (const auto action = word(to)) {
                point(node, {}, {.method = "GET", .path = join_paths(in.path, {})}, *action, in);
            }
        } else if (name == "resources" || name == "resource") {
            resources(node, name == "resource", args, body, in, depth);
        } else if (name == "namespace" || name == "scope" || name == "controller") {
            inner(name, args, body, in, depth);
        } else if (name == "member") {
            auto there = in;
            there.path = in.member;
            block(body, there, depth);
        } else if (name == "collection" || name == "constraints" || name == "defaults" ||
                   name == "authenticate" || name == "authenticated" || name == "unauthenticated") {
            auto there = in;
            if (name == "collection") {
                there.nested = there.member = in.path;
            }
            block(body, there, depth);
        }
    }

    /// Routes to `to`: `pages#show`, or an action of the controller around.
    void point(TSNode call, TSNode named, ServedPath one, std::string_view to, const Scope& in) {
        const auto hash = to.find('#');
        one.action = std::string(hash == std::string_view::npos ? to : to.substr(hash + 1));
        serve(call, named, std::move(one), in,
              hash == std::string_view::npos ? in.controller : std::string(to.substr(0, hash)));
    }

    void verb(TSNode node, std::string_view name, const Arguments& args, const Scope& in) {
        std::string method = http_method(name);
        if (const auto via = words(option(args, "via")); !via.empty()) {
            method.clear();
            for (const auto& each : via) {
                method += (method.empty() ? "" : "|") + http_method(each);
            }
        }
        const auto on = word(option(args, "on"));
        const auto to = word(option(args, "to"));
        const auto action = word(option(args, "action"));
        const auto controller = word(option(args, "controller"));
        const auto& base = in.member.empty()      ? in.path
                           : on == "collection"   ? in.path
                           : on == "member"       ? in.member
                           : in.path == in.member ? in.path
                                                  : in.nested;
        const auto add = [&](TSNode at, const std::string& path, std::string_view target) {
            auto there = in;
            there.controller = controller.value_or(in.controller);
            point(node, at, {.method = method, .path = join_paths(base, path)}, target, there);
        };
        for (const auto& [key, value] : args.pairs) { // `get "/y" => "pages#y"`
            if (type(key) == "string") {
                if (const auto path = word(key), target = word(value); path && target) {
                    add(key, *path, *target);
                }
            }
        }
        for (const auto at : args.plain) { // `get :stats, :top`
            const auto path = word(at);
            if (!path) {
                continue;
            }
            if (to || action) {
                add(at, *path, to ? *to : *action);
                continue;
            }
            auto bare = std::string_view(*path);
            bare.remove_prefix(bare.starts_with('/') ? 1 : 0);
            const auto slash = bare.find('/');
            if (slash == std::string_view::npos && in.controller.empty() && in.path.size() > 1 &&
                in.path.find_first_of(":*(") == std::string::npos) {
                // `namespace :users do get :index`: the path says it, `users#index`.
                auto root = in;
                root.module.clear();
                point(node, at, {.method = method, .path = join_paths(base, *path)},
                      in.path.substr(1) + "#" + std::string(bare), root);
            } else if (slash == std::string_view::npos) {
                add(at, *path, bare);
            } else if (in.controller.empty() && bare.find_first_of(":*(") == bare.npos) {
                // `get "users/list"` is `users#list`.
                const auto last = bare.rfind('/');
                add(at, *path,
                    std::string(bare.substr(0, last)) + "#" + std::string(bare.substr(last + 1)));
            }
        }
    }

    void resources(TSNode node, bool one, const Arguments& args, TSNode body, const Scope& in,
                   int depth) {
        const auto only = words(option(args, "only"));
        const auto except = words(option(args, "except"));
        const auto base = in.member.empty() || in.path == in.member ? in.path : in.nested;
        for (const auto at : args.plain) {
            const auto name = word(at);
            if (!name) {
                continue;
            }
            auto there = in;
            there.module = under(in.module, word(option(args, "module")).value_or(""));
            there.controller =
                word(option(args, "controller")).value_or(one ? plural(*name) : *name);
            there.path = join_paths(base, word(option(args, "path")).value_or(*name));
            const auto id = word(option(args, "param")).value_or("id");
            there.member = one ? there.path : there.path + "/:" + id;
            there.nested = one ? there.path : there.path + "/:" + singular(*name) + "_" + id;
            // `only: []`, `only: :none`: what is nested in it, and no route of its own.
            const bool none = std::ranges::find(only, "none") != only.end() ||
                              (only.empty() && text(option(args, "only")).starts_with('['));
            auto served = resource_routes("rails", there.path, only, except);
            for (auto& r : none ? std::vector<ServedPath>{} : served) {
                if (const auto place = r.path.find("/:id"); place != std::string::npos) {
                    r.path.replace(place, 4, one ? std::string{} : "/:" + id);
                }
                if (one && r.action == "index") {
                    continue; // there is one of it: no list
                }
                serve(node, at, std::move(r), there, there.controller);
            }
            block(body, there, depth);
        }
    }

    void inner(std::string_view name, const Arguments& args, TSNode body, const Scope& in,
               int depth) {
        auto there = in;
        const auto first = args.plain.empty() ? std::nullopt : word(args.plain.front());
        if (!args.plain.empty() && !first) {
            return; // `scope(prefix) do`: the paths under it are not known
        }
        auto path = word(option(args, "path"));
        auto module = word(option(args, "module"));
        if (name == "namespace") {
            path = path ? path : first;
            module = module ? module : first;
        } else if (name == "scope") {
            path = path ? path : first;
        } else {
            there.controller = first.value_or("");
        }
        if (const auto controller = word(option(args, "controller"))) {
            there.controller = *controller;
        }
        const auto base = in.member.empty() || in.path == in.member ? in.path : in.nested;
        there.path = path && !path->empty() ? join_paths(base, *path) : base;
        there.member.clear();
        there.nested.clear();
        there.module = under(in.module, module.value_or(""));
        block(body, there, depth);
    }

    std::string_view source_;
    std::vector<RawRoute> out_;
};

} // namespace

std::vector<RawRoute> rails_routes(TSNode block, std::string_view source) {
    // `Admin::Engine.routes.draw`: an engine's controllers are in its module.
    Scope in;
    constexpr std::string_view field = "receiver";
    const auto receiver = ts_node_child_by_field_name(parse::parent_of(block), field.data(),
                                                      static_cast<std::uint32_t>(field.size()));
    if (!ts_node_is_null(receiver)) {
        const auto on = parse::node_text(receiver, source);
        if (const auto engine = on.find("::Engine."); engine != std::string_view::npos) {
            in.module = std::string(on.substr(0, engine));
        }
    }
    Reader reader(source);
    reader.block(block, in, 0);
    return reader.take();
}

} // namespace ulsp::analysis::extract::detail
