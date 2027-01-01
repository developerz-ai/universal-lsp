#include "analysis/extract/python_cls.hpp"

namespace ulsp::analysis::extract {

std::uint32_t class_of_cls(const FileFacts& facts, std::uint32_t enclosing) {
    const auto& defs = facts.defs;
    for (auto d = enclosing; d != kNone && !names_type(defs.kind[d]); d = defs.parent[d]) {
        const auto parameter = facts.parameter(d, kCls);
        if (parameter == kNone) {
            continue; // a function in the method sees its names
        }
        const auto cls = defs.parent[d];
        const bool called_on = (facts.params.keyword[parameter] & Params::kCalledOn) != 0;
        return called_on && cls != kNone && names_type(defs.kind[cls]) ? cls : kNone;
    }
    return kNone;
}

} // namespace ulsp::analysis::extract
