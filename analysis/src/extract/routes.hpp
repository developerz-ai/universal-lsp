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

#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// The paths one route may be served under, its prefixes multiplied: each
/// region's alternatives times the next's. Bounded, what a file gives grows
/// with its lines; the combinations past the bound give no route.
inline constexpr std::size_t kMostPrefixes = 16;

/// The longest path a route may have: one past it is not built.
inline constexpr std::size_t kLongestRoutePath = 2048;

/// What one file's route names may take, in bytes: past it, no more are built.
inline constexpr std::size_t kMostRouteBytes = std::size_t{1} << 20;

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
    /// @route.block: the route is one only when a @route.router of this node, before
    /// it, has the name `on` has.
    TSNode block{};
    TSNode controller{};
    TSNode action{};
    std::vector<TSNode> only;
    std::vector<TSNode> except;
    bool whole = false;              // no prefix goes before any of its paths (Rails)
    std::vector<TSNode> whole_paths; // @route.path.whole: no prefix goes before these
    bool pieces = false;             // @route.path.piece: its paths are one, in pieces
    bool servemux = false;           // `#set! route.servemux`: `GET /x` is a method and a path
    bool tokens = false;             // `#set! route.tokens`: ASP.NET's `[action]` is filled
    std::vector<ServedPath> served;  // filled by compose()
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
    /// @route.chain: goes before the routes called on what it returns
    /// (`app.MapGroup("/api").MapGet(...)`), not those written in it.
    bool chain = false;
    bool tokens = false; // `#set! route.tokens`: ASP.NET's `[controller]` is filled
};

/// What one file says of its routes.
class Routes {
public:
    explicit Routes(std::string_view source) : source_(source) {}

    /// The `@definition.route` and `@route.*` captures of one match.
    void add(const parse::CompiledQuery& query, const parse::Match& match);

    /// None to compose: no route, and no bound has cut one (a file whose
    /// every route was cut still says it is partial).
    bool empty() const { return routes_.empty() && !partial_; }

    /// Some route is registered on a router this file may name by a variable.
    bool names_routers() const;

    /// Which variable each router's name added since the last call means where
    /// it is written: `site(node)` is the position of its binding by the
    /// language's locals query, nullopt for none. Without this, a name is
    /// every router of that name.
    template <class Site>
    void bind(const Site& site) {
        const auto add = [&](TSNode node) {
            if (!ts_node_is_null(node)) {
                const std::optional<std::uint32_t> at = site(node);
                bound_.insert_or_assign(ts_node_start_byte(node), at ? *at : kUnbound);
            }
        };
        for (; bound_routes_ < routes_.size(); ++bound_routes_) {
            add(routes_[bound_routes_].on);
        }
        for (; bound_prefixes_ < prefixes_.size(); ++bound_prefixes_) {
            const auto& p = prefixes_[bound_prefixes_];
            add(p.on);
            add(p.binds);
            add(p.mounts);
        }
    }

    /// Merges the parts, joins prefixes and names each route; in document
    /// order. `function_body`: the range of the function called `name`, empty
    /// when the file has none or several. `partial`: set when a bound left
    /// some of them out (kMostRouteBytes, kLongestRoutePath, kMostPrefixes).
    template <class FunctionBody>
    std::vector<RawRoute> compose(const FunctionBody& function_body, bool& partial) && {
        for (auto& p : prefixes_) {
            mounted_.push_back(ts_node_is_null(p.mounts) ? Span{} : function_body(text(p.mounts)));
        }
        auto out = std::move(*this).compose_all();
        partial = partial_;
        return out;
    }

private:
    static constexpr std::uint64_t kUnbound = std::numeric_limits<std::uint64_t>::max();

    /// A router: its name, and the variable that name means where it is written.
    using Router = std::pair<std::string_view, std::uint64_t>;

    std::string_view text(TSNode node) const;
    Router router(TSNode name) const;
    /// For each route, the indexes of the `regions` that hold it: one sweep.
    std::vector<std::vector<std::uint32_t>> holders(std::span<const Span> regions) const;
    void index_routers();
    std::string literal(TSNode node) const;
    std::vector<std::string> words(std::span<const TSNode> lists) const;
    std::vector<RawRoute> compose_all() &&;
    /// Its block has made the router it is registered on.
    bool on_made_router(const RawRoute& route) const;
    void merge();
    /// A prefix's path, its tokens filled.
    std::string prefix_path(const RawPrefix& p) const;
    /// The prefixes by the region they hold, each distinct path once: built once
    /// per file, so a route reads its prefixes without comparing them again.
    void group_prefixes(std::span<const Span> regions);
    /// The paths that go before the route's own: one for each way it is reached.
    /// `around`: the groups that hold it.
    std::vector<std::string> prefixes_of(const RawRoute& route,
                                         std::span<const std::uint32_t> around);
    /// The paths of the groups chained on the call the route is (`@route.chain`),
    /// outermost first, joined. `root`: the router the outermost is made on, if named.
    std::string chained_prefix(const RawRoute& route, TSNode& root) const;
    /// The same, down from `call`.
    std::string chain_from(TSNode call, TSNode& root) const;
    /// The path a router's maker gives it, groups chained before it first;
    /// `root`, as chained_prefix's.
    std::string maker_path(const RawPrefix& maker, TSNode& root) const;
    /// What goes before the paths registered on a router: one path for each way
    /// it is reached (mounted in two places, two).
    std::vector<std::string> router_prefix(TSNode on, std::uint32_t at, bool self, int depth);
    void serve(RawRoute& route, std::span<const std::uint32_t> around,
               std::span<const std::uint32_t> named);
    /// The route served at `path` (or the convention's routes under it).
    void serve_at(RawRoute& route, std::span<const std::uint32_t> named, const std::string& method,
                  std::string path, std::string_view action);
    /// `scoped`: a controller the scopes around name serves it when it names none.
    void name_controller(const RawRoute& route, std::span<const std::uint32_t> named,
                         ServedPath& out, bool scoped) const;
    /// ASP.NET's `[controller]` in an action's own template: the name of the
    /// class the action is in, less `Controller`; nullopt outside one.
    std::optional<std::string_view> controller_token(const RawRoute& route) const;
    /// Takes `bytes` of the file's route names; false, the facts partial, when
    /// that is past kMostRouteBytes.
    bool spend(std::size_t bytes);

    std::string_view source_;
    std::vector<RawRoute> routes_;
    std::vector<RawPrefix> prefixes_;
    /// By block and name: where the first @route.router of that name starts.
    std::map<std::pair<const void*, std::string_view>, std::uint32_t> made_in_;
    std::vector<Span> mounted_; // per prefix: the body of the function it mounts

    /// One region's prefixes: `@RequestMapping({"/a", "/b"})`, a router mounted twice.
    struct PrefixGroup {
        Span region;
        std::vector<std::string> paths; // distinct, in the order written
    };

    static constexpr std::uint32_t kNoGroup = std::numeric_limits<std::uint32_t>::max();
    std::vector<PrefixGroup> groups_;
    std::vector<std::uint32_t> group_of_; // per prefix: its group; kNoGroup without a path

    std::unordered_map<std::uint32_t, std::uint64_t> bound_; // by a name's start: its variable
    std::size_t bound_routes_ = 0;
    std::size_t bound_prefixes_ = 0;
    /// The routers each prefix makes, in the order written; those made of a
    /// name of their own (`api := api.Group(...)`), by name alone too.
    std::map<Router, std::vector<const RawPrefix*>> made_;
    std::map<std::string_view, std::vector<const RawPrefix*>> made_by_name_;
    /// The prefixes that mount each router, in the order written.
    std::map<Router, std::vector<const RawPrefix*>> mounted_by_;
    /// The @route.chain prefixes, by their node.
    std::unordered_map<const void*, const RawPrefix*> chains_;
    std::size_t route_bytes_ = 0; // of the route names composed so far
    bool partial_ = false;
};

/// The routes of one Rails `routes.draw do ... end` block, paths whole and
/// controllers by Rails' naming.
/// `cut`: set when a bound left lines of it unread.
std::vector<RawRoute> rails_routes(TSNode block, std::string_view source, bool& cut);

/// Rails: `admin/user_profiles` as `Admin::UserProfiles`.
std::string class_path(std::string_view name);

/// The seven routes `resources` stands for, by convention: `rails`, `phoenix`
/// or `laravel` (and `laravel.api`). `path` is the collection's; `member` what
/// stands for one of it after that (`/:slug`, `""` for a singular resource),
/// nullopt for the convention's own. `only` absent is every action; given and
/// empty, none.
std::vector<ServedPath> resource_routes(std::string_view convention, std::string_view path,
                                        std::optional<std::string_view> member,
                                        std::optional<std::span<const std::string>> only,
                                        std::span<const std::string> except);

/// ASP.NET: `api/[controller]` on `UsersController` is `api/Users`; `[action]`
/// on `List()` is `List`. Every one in `path`.
void fill_token(std::string& path, std::string_view token, std::string_view name);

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
