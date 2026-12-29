// The innermost definition around any place of a file, by what stands in what. A definition's
// `parent` does not tell: `self.x = x` in a Python `__init__` and the promoted parameter of a PHP
// constructor are members of the class, and what comes after them stands in the method.
#ifndef ULSP_ANALYSIS_EXTRACT_DEFINITIONS_AROUND_HPP
#define ULSP_ANALYSIS_EXTRACT_DEFINITIONS_AROUND_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <vector>

namespace ulsp::analysis::extract {

class DefinitionsAround {
public:
    /// Goes through `defs`, which has to outlive this, once.
    explicit DefinitionsAround(const Defs& defs);

    /// The last definition whose text has byte `offset`, or kNone: a binary search, and one step
    /// for each level that ended before it.
    std::uint32_t at(std::uint32_t offset) const;

private:
    const Defs* defs_;
    std::vector<std::uint32_t> outer_; // by definition: the last before it that it begins in
};

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_DEFINITIONS_AROUND_HPP
