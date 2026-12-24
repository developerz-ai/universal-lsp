// The paths that go before a route's own: the regions around it (a class's
// `@RequestMapping`, a group's block), each one's paths written once, the
// routers it is registered on, and the groups chained on the call it is.
#include "analysis/parse/parent_cache.hpp"
#include "collector_nodes.hpp"
#include "routes.hpp"

#include <algorithm>
#include <map>
#include <ranges>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

std::uint32_t width(Span s) {
    return s.end - s.begin;
}

} // namespace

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
        if (ts_node_is_null(prefixes_[i].path) || prefixes_[i].chain) {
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
                                             std::span<const std::uint32_t> holding) {
    std::vector<std::uint32_t> around(holding.begin(), holding.end());
    std::ranges::sort(around, std::ranges::greater{},
                      [&](std::uint32_t g) { return width(groups_[g].region); });
    TSNode root{};
    const auto chained = chained_prefix(route, root);
    // `g.MapGroup("/v2").MapPost(...)`: the chain is made on the router.
    const auto on = ts_node_is_null(route.on) ? root : route.on;
    auto own = router_prefix(on, ts_node_start_byte(route.node), false, 0);
    for (auto& path : own) {
        path = chained.empty() ? path : path.empty() ? chained : join_paths(path, chained);
    }
    std::vector<std::string> out{std::string{}};
    const auto product = [&](const std::vector<std::string>& paths) {
        std::vector<std::string> longer;
        for (const auto& before : out) {
            for (const auto& path : paths) {
                if (longer.size() == kMostPrefixes) {
                    partial_ = true; // the other ways it is reached are left out
                    out = std::move(longer);
                    return;
                }
                longer.push_back(before.empty() ? path
                                 : path.empty() ? before
                                                : join_paths(before, path));
            }
        }
        out = std::move(longer);
    };
    for (const auto g : around) {
        product(groups_[g].paths);
    }
    product(own);
    return out;
}

std::string Routes::chained_prefix(const RawRoute& route, TSNode& root) const {
    // The call the route is: its own node, or what it is the arguments of.
    auto call = route.node;
    if (const auto parent = parse::parent_of(call); !ts_node_is_null(parent)) {
        constexpr std::string_view field = "arguments";
        const auto args = ts_node_child_by_field_name(parent, field.data(),
                                                      static_cast<std::uint32_t>(field.size()));
        call = ts_node_eq(args, call) ? parent : call;
    }
    return chain_from(call, root);
}

std::string Routes::chain_from(TSNode call, TSNode& root) const {
    if (chains_.empty()) {
        return {};
    }
    // What it is called on is written first: down the first named child, the
    // innermost group last.
    std::vector<const RawPrefix*> chain;
    constexpr int kLongestChain = 32;
    for (int depth = 0; depth < kLongestChain && ts_node_named_child_count(call) > 0; ++depth) {
        call = ts_node_named_child(call, 0);
        if (const auto it = chains_.find(call.id); it != chains_.end()) {
            chain.push_back(it->second);
        }
    }
    if (!chain.empty()) {
        root = chain.back()->on; // the router the outermost group is made on
    }
    std::string out;
    for (const auto* p : chain | std::views::reverse) {
        const auto path = literal(p->path);
        out = out.empty() ? path : join_paths(out, path);
    }
    return out;
}

std::string Routes::maker_path(const RawPrefix& maker, TSNode& root) const {
    // `g = app.MapGroup("/api").MapGroup("/v1")`: the groups chained before
    // the call that writes the path: the one whose `arguments` hold it, at
    // most three levels up. Its own path is not one of them.
    constexpr std::string_view field = "arguments";
    TSNode call{};
    auto below = maker.path;
    for (int level = 0; level < 3 && ts_node_is_null(call); ++level) {
        const auto up = parse::parent_of(below);
        if (ts_node_is_null(up)) {
            break;
        }
        const auto args =
            ts_node_child_by_field_name(up, field.data(), static_cast<std::uint32_t>(field.size()));
        call = ts_node_eq(args, below) ? up : TSNode{};
        below = up;
    }
    const auto chained = ts_node_is_null(call) ? std::string{} : chain_from(call, root);
    const auto own = literal(maker.path);
    return chained.empty() ? own : join_paths(chained, own);
}

} // namespace ulsp::analysis::extract::detail
