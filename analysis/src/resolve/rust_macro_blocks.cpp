#include "rust_macro_blocks.hpp"

#include <algorithm>
#include <tuple>

namespace ulsp::analysis::resolve {

using extract::kNone;

RustOpaqueBlocks::RustOpaqueBlocks(std::span<const extract::Span> blocks,
                                   const std::vector<bool>& opaque,
                                   std::span<const extract::Span> modules) {
    // Blocks and modules nest. Swept in order, each one sets what holds inside it, and
    // its end gives back what held around it.
    struct Scope {
        extract::Span span;
        bool module = false;
        bool opaque = false;
    };

    std::vector<Scope> scopes;
    scopes.reserve(blocks.size() + modules.size());
    for (std::size_t i = 0; i < blocks.size(); ++i) {
        scopes.push_back({blocks[i], false, opaque[i]});
    }
    for (const auto module : modules) {
        scopes.push_back({module, true, false});
    }
    std::ranges::sort(scopes, {}, [](const Scope& s) {
        return std::tuple{s.span.begin, ~s.span.end, !s.module};
    });
    std::vector<std::pair<std::uint32_t, std::uint32_t>> open; // end, what holds after it
    auto holds = kNone;
    const auto close_until = [&](std::uint32_t at) {
        while (!open.empty() && open.back().first <= at) {
            holds = open.back().second;
            marks_.emplace_back(open.back().first, holds);
            open.pop_back();
        }
    };
    for (const auto& scope : scopes) {
        close_until(scope.span.begin);
        open.emplace_back(scope.span.end, holds);
        holds = scope.module ? kNone : scope.opaque ? scope.span.begin : holds;
        marks_.emplace_back(scope.span.begin, holds);
    }
    close_until(kNone);
}

std::optional<std::uint32_t> RustOpaqueBlocks::around(std::uint32_t at) const {
    // The last mark at or before `at`: several at one offset, the last one counts.
    const auto after =
        std::ranges::upper_bound(marks_, at, {}, [](const auto& m) { return m.first; });
    if (after == marks_.begin() || std::prev(after)->second == kNone) {
        return std::nullopt;
    }
    return std::prev(after)->second;
}

} // namespace ulsp::analysis::resolve
