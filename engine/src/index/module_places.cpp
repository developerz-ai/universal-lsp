#include "index/module_places.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/injections.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/time_limit.hpp"
#include "analysis/parse/tree_walk.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::Span;
using analysis::parse::field;
using analysis::parse::Language;
using analysis::parse::named_children;
using analysis::parse::node_text;
using analysis::parse::type_of;

template <std::size_t N>
bool one_of(std::string_view word, const std::array<std::string_view, N>& words) {
    return std::ranges::find(words, word) != words.end();
}

/// Which argument of what gives a path to a module is that module, and how many it takes at least:
/// `get "/", Till, :open`. Below it goes whatever the scopes around it say. At 0 none: any function
/// may be called `get`, and a module that it takes elsewhere is the one that is written.
struct Route {
    std::size_t at = 0;
    std::size_t least = 0;
};

Route route_of(std::string_view called) {
    constexpr std::array<std::string_view, 9> verbs{"get",  "post",    "put",     "patch", "delete",
                                                    "head", "options", "connect", "trace"};
    constexpr std::array<std::string_view, 4> others{"live", "forward", "resources", "scope"};
    if (called == "match") { // `match :get, "/", Till, :open`
        return {.at = 2, .least = 4};
    }
    return one_of(called, verbs)    ? Route{.at = 1, .least = 3}
           : one_of(called, others) ? Route{.at = 1, .least = 2}
                                    : Route{};
}

/// What puts a module before the paths below it, where it says one.
bool holds_routes(std::string_view called) {
    return called == "scope" || called == "resources";
}

class Walk {
public:
    Walk(const analysis::parse::LanguageRegistry& languages, std::string_view text,
         const std::stop_token& stop)
        : languages_(languages), text_(text), stop_(stop) {}

    /// False when it was stopped.
    bool read(const Language& language, std::span<const TSRange> ranges, int deep) {
        constexpr int most = 3; // the code in the template of a file
        const auto parsed = analysis::parse::parse({.language = language.ts_language(),
                                                    .bytes = text_,
                                                    .old_tree = nullptr,
                                                    .included_ranges = ranges},
                                                   stop_);
        if (!parsed) {
            return false;
        }
        const auto root = ts_tree_root_node(parsed.value().get());
        const bool code = language.id() == "elixir";
        above_.clear();
        const bool whole = analysis::parse::walk_tree(
            root,
            [&](TSNode node) {
                const auto kind = type_of(node);
                if (code && kind == "call" && called(node) == "quote") {
                    out_.quotes.push_back({ts_node_start_byte(node), ts_node_end_byte(node)});
                } else if (kind == (code ? "alias" : "module")) {
                    add(node);
                }
                above_.push_back(node);
                return !analysis::parse::TimeLimit::reached() && !stop_.stop_requested();
            },
            [&] { above_.pop_back(); });
        const auto injections = deep < most ? language.injections_query() : nullptr;
        if (!whole || injections == nullptr) {
            return whole;
        }
        const auto inside = analysis::parse::find_injections(
            *injections, root, text_,
            {.match_limit = language.rules().match_limit, .stop = stop_, .locals = nullptr});
        return !inside.run.cancelled &&
               std::ranges::all_of(inside.regions, [&](const auto& region) {
                   const auto* guest = languages_.find_by_name(region.language_name);
                   return guest == nullptr || (guest->id() != "elixir" && guest->id() != "heex") ||
                          read(*guest, region.ranges, deep + 1);
               });
    }

    ModulePlaces take() {
        std::ranges::sort(out_.places, {}, &ModulePlace::begin);
        std::ranges::sort(out_.quotes, {}, &Span::begin);
        std::uint32_t end = 0;
        std::erase_if(out_.quotes, [&](const Span& each) {
            const bool inside = each.begin < end;
            end = std::max(end, each.end);
            return inside;
        });
        return std::move(out_);
    }

private:
    std::string_view called(TSNode call) const {
        const auto target = field(call, "target");
        return type_of(target) == "identifier" ? node_text(target, text_) : std::string_view{};
    }

    /// The one `up` above the node that is read: 0 is what it stands in.
    TSNode over(std::size_t up) const {
        return up < above_.size() ? above_[above_.size() - 1 - up] : TSNode{};
    }

    void add(TSNode node) {
        ModulePlace place{.begin = ts_node_start_byte(node),
                          .end = ts_node_end_byte(node),
                          .at = ts_node_start_byte(node)};
        std::size_t up = 0; // to what holds all that is written
        if (type_of(over(0)) == "tuple" && type_of(over(1)) == "dot") {
            place.kind = ModulePlace::Kind::behind;
            place.before.push_back(node_text(field(over(1), "left"), text_));
            up = 2;
        } else if (type_of(over(0)) == "dot") {
            const auto right = field(over(0), "right");
            if (ts_node_eq(right, node)) {
                place.kind = ModulePlace::Kind::behind;
                place.before.push_back(node_text(field(over(0), "left"), text_));
                up = 1;
            } else if (type_of(right) == "tuple") {
                for (const TSNode item : named_children(right)) {
                    place.items.push_back(node_text(item, text_));
                }
                up = 1;
            }
        }
        if (place_in_a_call(place, up == 0 ? node : over(up - 1), up)) {
            out_.places.push_back(std::move(place));
        }
    }

    /// What the call says of `written`, one of its arguments. False: it names no module there.
    bool place_in_a_call(ModulePlace& place, TSNode written, std::size_t up) const {
        constexpr std::array<std::string_view, 4> directives{"alias", "import", "require", "use"};
        const bool named = type_of(over(up)) == "pair"; // `as: Till`
        const std::size_t list = named ? up + 2 : up;   // up to the arguments
        const auto call = over(list + 1);
        if (type_of(over(list)) != "arguments" || type_of(call) != "call") {
            return true;
        }
        const auto calls = called(call);
        if (named) {
            const auto key = node_text(field(over(up), "key"), text_);
            if (!(key.starts_with("alias:") && holds_routes(calls))) {
                return !(key.starts_with("as:") && one_of(calls, directives));
            }
        }
        if (ts_node_eq(ts_node_named_child(over(list), 0), written)) {
            if (calls == "defmodule" || calls == "defprotocol") {
                return false;
            }
            place.at = one_of(calls, directives) ? ts_node_start_byte(call) : place.at;
        }
        if (place.kind == ModulePlace::Kind::plain &&
            (named || is_routed(over(list), written, calls)) && !stands_apart(over(list), calls)) {
            for (const TSNode around : std::span(above_).first(above_.size() - list - 2)) {
                if (type_of(around) == "call" && holds_routes(called(around))) {
                    add_scope(place, around);
                }
            }
        }
        return true;
    }

    /// Whether `written`, one of `arguments`, is what the route `calls` gives its path to.
    bool is_routed(TSNode arguments, TSNode written, std::string_view calls) const {
        const Route route = route_of(calls);
        std::size_t count = 0;
        bool there = false;
        for (const TSNode given : named_children(arguments)) {
            if (type_of(given) != "comment") {
                there = there || (count == route.at && ts_node_eq(given, written));
                ++count;
            }
        }
        return route.at != 0 && there && count >= route.least;
    }

    /// Whether a route says that no scope goes before its module: `get "/", Till, :open, alias:
    /// false`. What stands there before the options is given to the module, a list too.
    bool stands_apart(TSNode arguments, std::string_view calls) const {
        if (calls == "live" || holds_routes(calls)) {
            return false; // which have no such option for their own
        }
        const int behind = calls == "match" ? 4 : 3;
        int at = 0;
        for (const TSNode given : named_children(arguments)) {
            if (type_of(given) == "comment") {
                continue;
            }
            if (at++ == behind) {
                return type_of(given) == "keywords" && node_text(alias_of(given), text_) == "false";
            }
        }
        return false;
    }

    /// What `alias:` has among `keywords`; null where that is not there.
    TSNode alias_of(TSNode keywords) const {
        for (const TSNode pair : named_children(keywords)) {
            if (node_text(field(pair, "key"), text_).starts_with("alias:")) {
                return field(pair, "value");
            }
        }
        return {};
    }

    /// `Shop` of `scope "/", Shop do`, of `scope path: "/", alias: Shop do` and of `resources "/",
    /// Till, alias: Shop do`. With `false` in its place none of those around counts either.
    void add_scope(ModulePlace& place, TSNode scope) const {
        TSNode said{};
        for (const TSNode list : named_children(scope)) {
            if (type_of(list) != "arguments") {
                continue;
            }
            int at = 0;
            for (const TSNode given : named_children(list)) {
                if (type_of(given) == "comment") {
                    continue;
                }
                if (type_of(given) == "keywords") {
                    said = ts_node_is_null(said) ? alias_of(given) : said;
                } else if (at == 1 && called(scope) == "scope") {
                    said = given; // before any that the options say
                }
                ++at;
            }
        }
        const auto written = ts_node_is_null(said) ? "nil" : node_text(said, text_);
        if (written == "false") {
            place.before.clear();
            place.kind = ModulePlace::Kind::plain;
        } else if (written != "nil") {
            place.before.push_back(written);
            place.kind = ModulePlace::Kind::routed;
        }
    }

    const analysis::parse::LanguageRegistry& languages_;
    std::string_view text_;
    std::stop_token stop_;
    std::vector<TSNode> above_; // what the node that is read stands in, the root first
    ModulePlaces out_;
};

} // namespace

bool ModulePlaces::quoted(std::uint32_t at) const {
    const auto next = std::ranges::upper_bound(quotes, at, {}, &Span::begin);
    return next != quotes.begin() && at < std::prev(next)->end;
}

std::optional<ModulePlaces> module_places(const Language& language,
                                          const analysis::parse::LanguageRegistry& languages,
                                          std::string_view text, const std::stop_token& stop) {
    Walk walk(languages, text, stop);
    return walk.read(language, {}, 0) ? std::optional(walk.take()) : std::nullopt;
}

} // namespace ulsp::indexer
