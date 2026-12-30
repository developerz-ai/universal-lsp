// How far the constraint generator's walk may go (generator.hpp): levels,
// stack bytes and alias hops, each counted so the answer is the same on
// every compiler.
#ifndef ULSP_ANALYSIS_SRC_TYPES_WALK_LIMITS_HPP
#define ULSP_ANALYSIS_SRC_TYPES_WALK_LIMITS_HPP

#include "analysis/parse/children.hpp"

#include <cstddef>
#include <cstdint>

#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#endif

namespace ulsp::analysis::types::detail {

inline constexpr int kMaxNodeDepth = 200;
// Above what kMaxNodeDepth levels cost where frames are small (230 KiB, GCC
// unoptimised), so the levels decide there as before; under what the smallest
// thread stack leaves (512 KiB, macOS; 1 MiB, Windows, and Linux by cmake/ReleaseStatic.cmake).
inline constexpr std::uintptr_t kMaxWalkStack = std::uintptr_t{256} * 1024;
// How many aliases one name may lead through (`type A = B; type B = C; ...`):
// counted in a loop, so the same on every compiler.
inline constexpr std::size_t kMaxAliasHops = 200;

/// Where the stack is now, as a number: the frame of the caller.
inline std::uintptr_t stack_mark() noexcept {
#if defined(_MSC_VER) && !defined(__clang__)
    return reinterpret_cast<std::uintptr_t>(_AddressOfReturnAddress());
#else
    return reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
#endif
}

/// How far down a walk is that began at start().
class WalkDepth {
public:
    void start() noexcept { base_ = stack_mark(); }

    /// It may not go a level further: `depth` is past the cap, or the stack used since start()
    /// is, whichever way the stack grows.
    bool over(int depth) const noexcept {
        const auto here = stack_mark();
        const auto used = here < base_ ? base_ - here : here - base_;
        return depth > kMaxNodeDepth || used > kMaxWalkStack;
    }

private:
    std::uintptr_t base_ = 0;
};

// `expr` -> `call` -> `expr` costs two frames per tree node, with vectors and
// strings live on them. At kMaxNodeDepth that chain segfaulted at depth ~110
// on a 1 MiB Windows worker stack. 64 bounds the chain safely while staying
// well past ordinary source nesting; other walks keep the 200-node budget.
inline constexpr int kMaxExprDepth = 64;

/// A node of this many children is read with a cursor (parse::kWideNode).
inline constexpr std::uint32_t kWide = parse::kWideNode;

} // namespace ulsp::analysis::types::detail

#endif // ULSP_ANALYSIS_SRC_TYPES_WALK_LIMITS_HPP
