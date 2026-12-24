#ifndef ULSP_ANALYSIS_SRC_RESOLVE_ASKED_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_ASKED_HPP

#include "analysis/resolve/types.hpp"

#include <cstdint>
#include <map>
#include <utility>

namespace ulsp::analysis::resolve {

/// Classes above one another that a walk over bases goes through. What bounds its work is that
/// each class is asked once; this bounds the stack it stands on, far past what anybody writes
/// (RubyLookup's ancestors stop there too). Past it, what a class has is not known.
inline constexpr int kDeepestBase = 64;

/// A class being asked by a walk, for as long as this is alive. Naming a base can start a walk
/// inside another (a base that is a class's member): all of them stand on one stack, so
/// `open`, the workspace's, counts them together.
class OpenClass {
public:
    explicit OpenClass(int& open) : open_(open) { ++open_; }

    OpenClass(const OpenClass&) = delete;
    OpenClass& operator=(const OpenClass&) = delete;
    OpenClass(OpenClass&&) = delete;
    OpenClass& operator=(OpenClass&&) = delete;

    ~OpenClass() { --open_; }

    bool too_deep() const { return open_ > kDeepestBase; }

private:
    int& open_;
};

/// What a walk over classes and their bases has had of each class it asked: a base every
/// branch reaches is asked once, not once a branch.
template <class T>
using Asked = std::map<std::pair<FileId, std::uint32_t>, T>;

/// `answer()` of `cls`, worked out once. `unknown`: what a class that is among its own bases
/// (broken source) is told while it is asked.
template <class T, class Answer>
T once(Asked<T>& asked, SymRef cls, T unknown, Answer answer) {
    const auto [at, fresh] = asked.try_emplace({cls.file, cls.def}, std::move(unknown));
    if (fresh) {
        at->second = answer(); // a map's places stay where they are
    }
    return at->second;
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_ASKED_HPP
