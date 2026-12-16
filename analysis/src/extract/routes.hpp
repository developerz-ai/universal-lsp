// Routes: what a web framework is told to serve, and by which function. A route
// is a definition of kind `route` named by its method and path (`GET /users/:id`).
// Its handler is a reference in it like any other, a closure written in it, the
// definition it decorates, or an action named by a controller and a word; the
// last two are rows of FileFacts::routes.
//
// The queries say where a route and its parts are (rules.hpp, `@route.*`); here
// the parts of one route, spread over several matches, come together, and the
// prefixes this file states go before the path.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_ROUTES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_ROUTES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/query_runner.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// One method and path, and the action that serves it when a name says so.
struct ServedPath {
    std::string method{};
    std::string path{};
    std::string controller{}; // a type as the language spells it; empty: none
    std::string action{};     // its method; empty: the controller itself
    bool exact = false;       // the source names both, no naming convention in between
};

/// A route as the matches give it.
struct RawRoute {
    TSNode node{};         // what the route encloses; its references are the route's
    bool declared = false; // by @definition.route, not only a @route.part
    std::vector<TSNode> paths;
    std::vector<TSNode> methods;
    std::string method;    // `#set! route.method`: without a @route.method
    std::string resources; // `#set! route.resources`: the convention to expand
    /// Names it is given (middleware and handler: it runs them all), or the one
    /// definition the route decorates.
    std::vector<TSNode> handlers;
    TSNode on{}; // the router it is registered on
    TSNode controller{};
    TSNode action{};
    std::vector<TSNode> only;
    std::vector<TSNode> except;
    bool whole = false;             // @route.path.whole: no prefix goes before it
    std::vector<ServedPath> served; // filled by compose()
};

/// A path that goes before others: of the routes written in `region`, or of
/// those registered on `binds`, or in or on `mounts`.
struct RawPrefix {
    TSNode region{};
    TSNode path{};
    TSNode binds{};
    TSNode mounts{};
    TSNode on{};
    TSNode module{};     // goes before a controller's name (Phoenix `scope "/", MyAppWeb`)
    TSNode controller{}; // of the routes that name only an action
};

/// What one file says of its routes.
class Routes {
public:
    explicit Routes(std::string_view source) : source_(source) {}

    /// The `@definition.route` and `@route.*` captures of one match.
    void add(const parse::CompiledQuery& query, const parse::Match& match);

    bool empty() const { return routes_.empty(); }

    /// Merges the parts, joins prefixes and names each route; in document
    /// order. `function_body`: the range of the function called `name`, empty
    /// when the file has none or several.
    template <class FunctionBody>
    std::vector<RawRoute> compose(const FunctionBody& function_body) && {
        for (auto& p : prefixes_) {
            mounted_.push_back(ts_node_is_null(p.mounts) ? Span{} : function_body(text(p.mounts)));
        }
        return std::move(*this).compose_all();
    }

private:
    std::string_view text(TSNode node) const;
    std::string literal(TSNode node) const;
    std::vector<std::string> words(std::span<const TSNode> lists) const;
    std::vector<RawRoute> compose_all() &&;
    void merge();
    std::string prefix_of(const RawRoute& route) const;
    std::string router_prefix(std::string_view name, std::uint32_t at, int depth) const;
    void serve(RawRoute& route) const;
    void name_controller(const RawRoute& route, ServedPath& out) const;

    std::string_view source_;
    std::vector<RawRoute> routes_;
    std::vector<RawPrefix> prefixes_;
    std::vector<Span> mounted_; // per prefix: the body of the function it mounts
};

/// The routes of one Rails `routes.draw do ... end` block, paths whole and
/// controllers by Rails' naming.
std::vector<RawRoute> rails_routes(TSNode block, std::string_view source);

/// The seven routes `resources` stands for, by convention: `rails`, `phoenix`
/// or `laravel` (and `laravel.api`). `path` is the collection's.
std::vector<ServedPath> resource_routes(std::string_view convention, std::string_view path,
                                        std::span<const std::string> only,
                                        std::span<const std::string> except);

/// `/a/` and `b` as `/a/b`; a regular expression (`^users/$`) stays as it is.
std::string join_paths(std::string_view before, std::string_view path);

/// `GET` for `get`, `HttpGet`, `MapGet`, `GetMapping`, `:get`, `"GET"`; `ANY`
/// for a word that is no HTTP method.
std::string http_method(std::string_view word);

/// `posts` for `post`, `post` for `posts`: the regular cases.
std::string plural(std::string_view word);
std::string singular(std::string_view word);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_ROUTES_HPP
