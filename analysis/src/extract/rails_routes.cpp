// Rails' `routes.draw do ... end`: what its nested `namespace`, `scope` and
// `resources` make of each line, by Rails' own rules. A line it does not read
// (`mount`, `devise_for`, `concern`, a path built at run time) gives no route.
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "def_attributes.hpp"
#include "routes.hpp"

#include <algorithm>
#include <cctype>
#include <optional>
#include <ranges>
#include <unordered_map>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

/// `namespace`, `scope` and `resources` in one another: no real file comes
/// near, and each one's paths are as long as the levels above it.
constexpr int kDeepest = 64;

/// The times one block is read. `resources :a, :b do` reads its block once per
/// name, so nested ones multiply: k names at each of d levels would be k^d
/// reads of the innermost. Bounded per block, what a file gives grows with its
/// lines; the pairings past the bound give no route.
constexpr int kMostReads = 64;

/// A controller or module only running the line names (`controller: pick()`):
/// what it serves is not known. No class name holds it.
constexpr std::string_view kUnread = "?";

/// The named children of `node`, in order: one cursor walk, not a search from
/// the first child for each.
std::vector<TSNode> named_children(TSNode node) {
    std::vector<TSNode> out;
    parse::TreeCursor cursor(node);
    for (bool more = ts_tree_cursor_goto_first_child(cursor.get()); more;
         more = ts_tree_cursor_goto_next_sibling(cursor.get())) {
        if (const auto child = cursor.node(); ts_node_is_named(child)) {
            out.push_back(child);
        }
    }
    return out;
}

/// Where a line is written.
struct Scope {
    std::string path;
    std::string module;     // `api/v1`; kUnread in it: not known
    std::string controller; // of a `resources`, or `controller :x do`; or kUnread
    std::string member;     // the path of one of them, in a `resources`
    std::string nested;     // the path of what belongs to one of them
    std::string bare;       // the path of the namespaces and scopes alone, no resource's
    bool shallow = false;   // `shallow: true`: a nested resource's members stand alone
    int depth = 0;          // the scopes this one is in
};

class Reader {
public:
    explicit Reader(std::string_view source) : source_(source) {}

    /// Every line of `node` and of what is nested in it, in the order written,
    /// with a stack of its own: how deep the source nests is no limit on it.
    void read(TSNode node, const Scope& in) {
        scopes_.push_back(in);
        stack_.push_back({.node = node, .scope = 0, .call = false});
        while (!stack_.empty()) {
            const auto line = stack_.back();
            stack_.pop_back();
            if (line.call) {
                const Scope there = scopes_[line.scope]; // a copy: scopes_ grows
                call(line.node, there);
                stack_.insert(stack_.end(), bodies_.rbegin(), bodies_.rend());
                bodies_.clear();
                continue;
            }
            const auto children = named_children(line.node);
            for (const auto child : children | std::views::reverse) {
                // `if Rails.env.development?` is read; a `def` only defines what
                // may be called, and registers nothing until it is.
                if (type(child) != "identifier" && type(child) != "method" &&
                    type(child) != "singleton_method") {
                    stack_.push_back(
                        {.node = child, .scope = line.scope, .call = type(child) == "call"});
                }
            }
        }
    }

    std::vector<RawRoute> take() { return std::move(out_); }

    /// A bound left some lines unread.
    bool cut() const { return cut_; }

private:
    static std::string_view type(TSNode node) { return ts_node_type(node); }

    static TSNode field(TSNode node, std::string_view name) {
        return ts_node_child_by_field_name(node, name.data(),
                                           static_cast<std::uint32_t>(name.size()));
    }

    std::string_view text(TSNode node) const {
        return ts_node_is_null(node) ? std::string_view{} : parse::node_text(node, source_);
    }

    /// `"a#{b}"`: what it says is known when it runs. `'a#{b}'` says `a#{b}`.
    static bool interpolated(TSNode string) {
        const auto parts = named_children(string);
        return std::ranges::any_of(parts, [](TSNode n) { return type(n) == "interpolation"; });
    }

    /// `:users`, `"users"`; nullopt for what only running it tells.
    std::optional<std::string> word(TSNode node) const {
        if (ts_node_is_null(node)) {
            return std::nullopt;
        }
        if (type(node) == "simple_symbol") {
            return std::string(text(node).substr(1));
        }
        if (type(node) == "string" && !interpolated(node)) {
            return std::string(unquote(text(node)));
        }
        return std::nullopt;
    }

    /// `:show`, `[:index, "show"]`, `%i[index show]`, `[]`; nullopt for a list
    /// only running it says (`ACTIONS`, `[:index, more]`) and for none given.
    std::optional<std::vector<std::string>> words(TSNode list) const {
        if (auto one = word(list)) {
            return std::vector{std::move(*one)};
        }
        if (ts_node_is_null(list) || (type(list) != "array" && type(list) != "symbol_array" &&
                                      type(list) != "string_array")) {
            return std::nullopt;
        }
        std::vector<std::string> out;
        for (const auto item : named_children(list)) {
            if (auto each = word(item)) {
                out.push_back(std::move(*each));
            } else if (type(item).starts_with("bare_") && !interpolated(item)) { // `%i[index]`
                out.emplace_back(text(item));
            } else if (!ts_node_is_extra(item)) { // a comment says none
                return std::nullopt;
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

    /// An option's word: kUnread when it is given but only running it says
    /// which, nullopt when it is not given.
    std::optional<std::string> given(const Arguments& args, std::string_view name) const {
        const auto value = option(args, name);
        if (ts_node_is_null(value)) {
            return std::nullopt;
        }
        return word(value).value_or(std::string(kUnread));
    }

    static std::string under(const std::string& module, const std::string& name) {
        return module.empty() || name.empty() ? module + name : module + "/" + name;
    }

    void serve(TSNode call, TSNode named, ServedPath one, const Scope& in,
               const std::string& controller) {
        // `to: '/pages#about'`: from the top, whatever namespace it is in.
        const auto path =
            controller.starts_with('/') ? controller.substr(1) : under(in.module, controller);
        if (!one.action.empty() && !controller.empty() && path.find(kUnread) == std::string::npos) {
            std::ranges::replace(one.action, '-', '_');
            one.controller = "::" + class_path(path) + "Controller";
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

    void call(TSNode node, const Scope& in) {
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
            auto there = in;
            there.controller = given(args, "controller").value_or(in.controller);
            // `to: proc { }`, `redirect('/x')`: `/` is served, by what only running it says.
            const auto target = ts_node_is_null(to) ? word(option(args, "action")) : word(to);
            point(node, {}, {.method = "GET", .path = join_paths(in.path, {})}, target.value_or(""),
                  there);
        } else if (name == "resources" || name == "resource") {
            resources(node, name == "resource", args, body, in);
        } else if (name == "namespace" || name == "scope" || name == "controller") {
            inner(name, args, body, in);
        } else if (name == "member") {
            auto there = in;
            there.path = in.member;
            nest(body, there);
        } else if (name == "shallow") {
            auto there = in;
            there.shallow = true;
            nest(body, there);
        } else if (name == "collection" || name == "constraints" || name == "defaults" ||
                   name == "authenticate" || name == "authenticated" || name == "unauthenticated") {
            auto there = in;
            if (name == "collection") {
                there.nested = there.member = in.path;
            }
            nest(body, there);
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
        if (const auto via = words(option(args, "via")); via && !via->empty()) {
            method.clear();
            for (const auto& each : *via) {
                method += (method.empty() ? "" : "|") + http_method(each);
            }
        }
        const auto on = word(option(args, "on"));
        const auto to = word(option(args, "to"));
        const auto action = word(option(args, "action"));
        const auto controller = given(args, "controller");
        // `to: proc { }`, `action: "#{x}"`: a route, served by what only running it says.
        const bool unread = (!ts_node_is_null(option(args, "to")) && !to) ||
                            (!ts_node_is_null(option(args, "action")) && !action);
        // `on: :new`: under the path of a new one, `/photos/new/preview`.
        const auto fresh = join_paths(in.path, "new");
        const auto& base = in.member.empty()      ? in.path
                           : on == "new"          ? fresh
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
                if (const auto path = word(key)) { // `=> redirect("/z")`: served, by nothing known
                    add(key, *path, word(value).value_or(""));
                }
            }
        }
        for (const auto at : args.plain) { // `get :stats, :top`
            const auto path = word(at);
            if (!path) {
                continue;
            }
            if (to || action || unread) {
                add(at, *path, unread ? std::string_view{} : to ? *to : *action);
                continue;
            }
            auto bare = std::string_view(*path);
            bare.remove_prefix(bare.starts_with('/') ? 1 : 0);
            const auto slash = bare.find('/');
            if (slash == std::string_view::npos && in.controller.empty() && !controller &&
                in.path.size() > 1 && in.path.find_first_of(":*(") == std::string::npos) {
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

    void resources(TSNode node, bool one, const Arguments& args, TSNode body, const Scope& in) {
        const auto only = words(option(args, "only"));
        const auto except = words(option(args, "except"));
        // `only: []`, `only: :none`: what is nested in it, and no route of its own.
        // `only: ACTIONS`: which routes are its own only running it says.
        const bool none =
            (!ts_node_is_null(option(args, "only")) && !only) ||
            (!ts_node_is_null(option(args, "except")) && !except) ||
            (only && (only->empty() || std::ranges::find(*only, "none") != only->end()));
        const auto path = given(args, "path");
        const auto param = given(args, "param");
        if (path == kUnread || param == kUnread) {
            return; // `path: "u#{x}"`: where it and what it nests are, only running it says
        }
        const auto base = in.member.empty() || in.path == in.member ? in.path : in.nested;
        const auto shallow_option = option(args, "shallow");
        const bool shallow =
            ts_node_is_null(shallow_option) ? in.shallow : type(shallow_option) == "true";
        for (const auto at : args.plain) {
            const auto name = word(at);
            if (!name) {
                continue;
            }
            auto there = in;
            there.module = under(in.module, given(args, "module").value_or(""));
            there.controller = given(args, "controller").value_or(one ? plural(*name) : *name);
            there.path = join_paths(base, path.value_or(*name));
            there.shallow = shallow;
            // Shallow, a nested one's members are under the scopes alone: `/comments/:id`.
            const auto members = shallow && !one && !in.member.empty()
                                     ? join_paths(in.bare, path.value_or(*name))
                                     : there.path;
            const auto id = param.value_or("id");
            there.member = there.path;
            there.nested = there.path;
            if (!one) {
                there.member = members;
                there.member.append("/:").append(id);
                there.nested = members;
                there.nested.append("/:").append(singular(*name)).append("_").append(id);
            }
            const std::vector<std::string> nothing;
            const auto listed = only ? std::optional(std::span(*only)) : std::nullopt;
            auto served = none ? std::vector<ServedPath>{}
                               : resource_routes("rails", there.path, one ? "" : "/:" + id, listed,
                                                 except.value_or(nothing));
            if (members != there.path) {
                const auto apart =
                    resource_routes("rails", members, "/:" + id, listed, except.value_or(nothing));
                for (auto& r : served) {
                    if (r.action != "index" && r.action != "create" && r.action != "new") {
                        r = *std::ranges::find(apart, r.action, &ServedPath::action); // a member's
                    }
                }
            }
            for (auto& r : served) {
                if (one && r.action == "index") {
                    continue; // there is one of it: no list
                }
                serve(node, at, std::move(r), there, there.controller);
            }
            nest(body, there);
        }
    }

    void inner(std::string_view name, const Arguments& args, TSNode body, const Scope& in) {
        auto there = in;
        auto first = args.plain.empty() ? std::nullopt : word(args.plain.front());
        if (!args.plain.empty() && !first) {
            if (name != "controller") {
                return; // `scope(prefix) do`: the paths under it are not known
            }
            first = std::string(kUnread); // `controller pick() do`: the paths are, not whose
        }
        auto path = given(args, "path");
        if (path == kUnread) {
            return; // `scope path: "/#{tenant}" do`
        }
        auto module = given(args, "module");
        if (name == "namespace") {
            path = path ? path : first;
            module = module ? module : first;
        } else if (name == "scope") {
            path = path ? path : first;
        } else {
            there.controller = first.value_or("");
        }
        if (const auto controller = given(args, "controller")) {
            there.controller = *controller;
        }
        const auto base = in.member.empty() || in.path == in.member ? in.path : in.nested;
        there.path = path && !path->empty() ? join_paths(base, *path) : base;
        there.bare = path && !path->empty() ? join_paths(in.bare, *path) : in.bare;
        there.member.clear();
        there.nested.clear();
        there.module = under(in.module, module.value_or(""));
        nest(body, there);
    }

    /// The lines of `body` are read in `there`, after the call's own.
    void nest(TSNode body, Scope there) {
        if (ts_node_is_null(body)) {
            return;
        }
        if (there.depth == kDeepest || ++reads_[ts_node_start_byte(body)] > kMostReads) {
            cut_ = true; // what it nests is not read: the file's routes are partial
            return;
        }
        ++there.depth;
        scopes_.push_back(std::move(there));
        bodies_.push_back({.node = body, .scope = scopes_.size() - 1, .call = false});
    }

    /// A node to read, and the scope it is read in.
    struct Line {
        TSNode node;
        std::size_t scope; // into scopes_
        bool call;         // a line of its own, not what holds them
    };

    std::string_view source_;
    std::vector<RawRoute> out_;
    std::vector<Scope> scopes_;
    std::vector<Line> stack_;                      // what is still to read, the next on top
    std::vector<Line> bodies_;                     // what the call just read nests, in order
    std::unordered_map<std::uint32_t, int> reads_; // by a block's start: the times it was read
    bool cut_ = false;
};

} // namespace

std::vector<RawRoute> rails_routes(TSNode block, std::string_view source, bool& cut) {
    const auto field = [](TSNode node, std::string_view name) {
        return ts_node_is_null(node)
                   ? TSNode{}
                   : ts_node_child_by_field_name(node, name.data(),
                                                 static_cast<std::uint32_t>(name.size()));
    };
    const auto text = [&](TSNode node) {
        return ts_node_is_null(node) ? std::string_view{} : parse::node_text(node, source);
    };
    // `Admin::Engine.routes.draw`: an engine's controllers are in its module.
    Scope in;
    const auto routes = field(parse::parent_of(block), "receiver");
    const auto engine = field(routes, "receiver");
    if (text(field(routes, "method")) == "routes" && !ts_node_is_null(engine) &&
        std::string_view(ts_node_type(engine)) == "scope_resolution" &&
        text(field(engine, "name")) == "Engine") {
        in.module = std::string(text(field(engine, "scope")));
    }
    Reader reader(source);
    reader.read(block, in);
    cut = cut || reader.cut();
    return reader.take();
}

} // namespace ulsp::analysis::extract::detail
