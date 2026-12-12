#include "lookup.hpp"

namespace ulsp::analysis::resolve {

std::vector<std::string> reexports_of(const extract::FileFacts& facts) {
    std::vector<std::string> out;
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        if (im.reexport[i] == 0) {
            continue;
        }
        std::string line(facts.str(im.spec[i]));
        for (std::uint32_t k = 0; k < im.bound_count[i]; ++k) {
            line += '';
            line += facts.str(im.bound_names[im.first_bound[i] + k]);
        }
        out.push_back(std::move(line));
    }
    return out;
}

} // namespace ulsp::analysis::resolve
