#ifndef ULSP_ANALYSIS_SRC_RESOLVE_ASKED_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_ASKED_HPP

#include "analysis/resolve/types.hpp"

#include <cstdint>
#include <map>
#include <tuple>

namespace ulsp::analysis::resolve {

/// What a walk over classes and their bases has had of each (class, depth) it asked: a base
/// every branch reaches is asked once, not once a branch.
template <class T>
using Asked = std::map<std::tuple<FileId, std::uint32_t, int>, T>;

/// `answer()` of `cls` at `depth`, worked out once.
template <class T, class Answer>
T once(Asked<T>& asked, SymRef cls, int depth, Answer answer) {
    const auto key = std::tuple(cls.file, cls.def, depth);
    if (const auto it = asked.find(key); it != asked.end()) {
        return it->second;
    }
    auto out = answer();
    asked.emplace(key, out);
    return out;
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_ASKED_HPP
