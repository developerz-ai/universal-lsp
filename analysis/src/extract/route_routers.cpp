// Routers: which variable a route is registered on, the routers that variable
// is made from and mounted on in this file, and what that puts before its paths
// (routes.hpp).
#include "collector_nodes.hpp"
#include "nested_spans.hpp"
#include "routes.hpp"

#include <algorithm>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

/// Prefixes of prefixes (`v1 := api.Group("/v1")`), and no cycle.
constexpr int kMostRouters = 8;

} // namespace

bool Routes::names_routers() const {
    return std::ranges::any_of(prefixes_, [](const RawPrefix& p) {
        return !ts_node_is_null(p.binds) || !ts_node_is_null(p.mounts);
    });
}

Routes::Router Routes::router(TSNode name) const {
    if (ts_node_is_null(name)) {
        return {};
    }
    const auto it = bound_.find(ts_node_start_byte(name));
    return {text(name), it == bound_.end() ? kUnbound : it->second};
}

void Routes::index_routers() {
    for (const auto& p : prefixes_) {
        if (!ts_node_is_null(p.binds)) {
            made_[router(p.binds)].push_back(&p);
            made_by_name_[text(p.binds)].push_back(&p);
        }
        if (!ts_node_is_null(p.mounts)) {
            mounted_by_[router(p.mounts)].push_back(&p); // in two places: a path for each
        }
    }
    const auto by_start = [](const RawPrefix* p) { return ts_node_start_byte(p->region); };
    for (auto& [name, list] : made_) {
        std::ranges::stable_sort(list, {}, by_start);
    }
    for (auto& [name, list] : made_by_name_) {
        std::ranges::stable_sort(list, {}, by_start);
    }
}

/// What goes before the paths registered on the router `on` at byte `at`:
/// where it was made, and each place this file mounts it, each with what goes
/// before its own router. `self`: `on` is what the prefix that makes it binds
/// (`api := api.Group(...)`), and means the router of that name before it.
/// Each step goes to a router made earlier, kMostRouters at most: routers
/// mounted on each other have no one path, and get none. A stack of steps and
/// one of the paths they make, not recursion; kMostPrefixes paths at most.
std::vector<std::string> Routes::router_prefix(TSNode on, std::uint32_t at, bool self, int depth) {
    using Paths = std::vector<std::string>;

    struct Step {
        enum class Kind : std::uint8_t { follow, path, join, combine, any } kind;
        TSNode on{};
        std::uint32_t at = 0;
        bool self = false;
        int depth = 0;
        std::string path{};
        std::size_t count = 0; // any: of the paths made last, how many sets are one
    };

    const auto last_before = [](const std::vector<const RawPrefix*>* list,
                                std::uint32_t before) -> const RawPrefix* {
        if (list == nullptr) {
            return nullptr;
        }
        const auto it = std::ranges::lower_bound(
            *list, before, {}, [](const RawPrefix* p) { return ts_node_start_byte(p->region); });
        return it == list->begin() ? nullptr : *std::prev(it);
    };
    const auto follow = [](TSNode router, std::uint32_t from, bool again, int level) {
        return Step{
            .kind = Step::Kind::follow, .on = router, .at = from, .self = again, .depth = level};
    };
    const auto path = [](std::string text) {
        return Step{.kind = Step::Kind::path, .path = std::move(text)};
    };
    std::vector<Step> steps{follow(on, at, self, depth)}; // the next on top
    std::vector<Paths> made;                              // the paths made, the last on top
    const auto pop = [&made] {
        auto top = std::move(made.back());
        made.pop_back();
        return top;
    };
    const auto add = [this](Paths& to, std::string one) {
        if (to.size() == kMostPrefixes) {
            partial_ = true;
        } else if (std::ranges::find(to, one) == to.end()) {
            to.push_back(std::move(one));
        }
    };
    while (!steps.empty()) {
        auto step = std::move(steps.back());
        steps.pop_back();
        if (step.kind == Step::Kind::path) {
            made.push_back({std::move(step.path)});
            continue;
        }
        if (step.kind == Step::Kind::any) { // each place it is mounted, in the order written
            Paths all;
            for (std::size_t i = 0; i < step.count; ++i) {
                for (auto& one : pop()) {
                    add(all, std::move(one));
                }
            }
            made.push_back(std::move(all));
            continue;
        }
        if (step.kind != Step::Kind::follow) {
            // join: a router's own path after what goes before it. combine: the
            // path a router is mounted at before the one it was made with.
            auto right = pop();
            auto left = pop();
            if (step.kind == Step::Kind::combine) {
                std::swap(left, right);
            }
            Paths both;
            for (const auto& l : left) {
                for (const auto& r : right) {
                    const bool keep = step.kind == Step::Kind::join ? l.empty() : r.empty();
                    add(both, keep ? (l.empty() ? r : l) : join_paths(l, r));
                }
            }
            made.push_back(std::move(both));
            continue;
        }
        const auto name = router(step.on);
        if (step.depth == kMostRouters) {
            return {std::string{}};
        }
        if (name.first.empty()) {
            made.push_back({std::string{}});
            continue;
        }
        const auto made_it = made_.find(name);
        const RawPrefix* maker =
            last_before(made_it == made_.end() ? nullptr : &made_it->second, step.at);
        if (maker == nullptr && step.self) {
            const auto by_name = made_by_name_.find(name.first);
            maker =
                last_before(by_name == made_by_name_.end() ? nullptr : &by_name->second, step.at);
        }
        const auto mounted_it = mounted_by_.find(name);
        const auto* mounters = mounted_it == mounted_by_.end() ? nullptr : &mounted_it->second;
        // Run in the reverse of the order pushed: what makes it, then what mounts it.
        if (mounters != nullptr) {
            steps.push_back({.kind = Step::Kind::combine});
            steps.push_back({.kind = Step::Kind::any, .count = mounters->size()});
            for (const auto* mounter : *mounters) { // the first written runs last: on top
                steps.push_back({.kind = Step::Kind::join});
                steps.push_back(path(literal(mounter->path)));
                const bool above = !ts_node_is_null(mounter->on) && router(mounter->on) != name;
                steps.push_back(above ? follow(mounter->on, ts_node_start_byte(mounter->region),
                                               false, step.depth + 1)
                                      : path({}));
            }
        }
        if (maker == nullptr) {
            steps.push_back(path({}));
            continue;
        }
        steps.push_back({.kind = Step::Kind::join});
        steps.push_back(path(literal(maker->path)));
        steps.push_back(ts_node_is_null(maker->on)
                            ? path({})
                            : follow(maker->on, ts_node_start_byte(maker->region),
                                     router(maker->on) == router(maker->binds), step.depth + 1));
    }
    return made.empty() ? Paths{std::string{}} : std::move(made.back());
}

std::vector<std::vector<std::uint32_t>> Routes::holders(std::span<const Span> regions) const {
    std::vector<Span> at; // routes_ are in document order
    at.reserve(routes_.size());
    for (const auto& r : routes_) {
        at.push_back(span_of(r.node));
    }
    return detail::holders(regions, at).of; // in the order the prefixes are written
}

} // namespace ulsp::analysis::extract::detail
