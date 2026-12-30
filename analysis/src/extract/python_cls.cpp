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
        const bool first = parameter == 0 || facts.params.owner[parameter - 1] != d;
        const bool of_class = cls != kNone && names_type(defs.kind[cls]) &&
                              (defs.modifiers[d] & modifier::static_) == 0;
        return first && of_class ? cls : kNone;
    }
    return kNone;
}

} // namespace ulsp::analysis::extract
