// What a name means that several imports of one scope bind.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_ONE_OF_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_ONE_OF_HPP

#include "outcome.hpp"

#include <cstddef>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

/// More statements that import one name than are gone through for each use of it: a generated file
/// uses it as often as it has them.
inline constexpr std::size_t kMostImports = std::size_t{4} * kCandidateCap;

inline Outcome none_of_them() {
    Outcome o;
    o.kind = Outcome::Kind::over_cap;
    return o;
}

/// What several imports of one name give together.
class OneOf {
public:
    /// Of an import that names no file here.
    void add_from_outside(const Outcome& found) {
        add(found);
        external_ = external_ || !found.found();
    }

    void add(const Outcome& found) {
        missed_ = missed_ || !found.certain();
        refs_.insert(refs_.end(), found.targets.begin(), found.targets.end());
    }

    Outcome outcome() {
        auto o = Outcome::of(std::move(refs_), graph::Provenance::resolved);
        if (missed_) {
            o.demote();
        }
        if (o.kind == Outcome::Kind::none && external_) {
            o.kind = Outcome::Kind::external;
        }
        return o;
    }

private:
    std::vector<SymRef> refs_;
    bool external_ = false;
    bool missed_ = false;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_ONE_OF_HPP
