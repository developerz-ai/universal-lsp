#include "written_types.hpp"

#include "analysis/extract/type_hints.hpp"

#include <algorithm>
#include <string_view>

namespace ulsp::analysis::resolve {

std::string written_type(const extract::FileFacts& facts, std::uint32_t def) {
    auto rest = facts.str(facts.defs.type[def]);
    std::string out;
    // In front of the first name, of an argument, and of a step's other type:
    // `in:3:List<in:3/7:Kit>`, `Repo store~in:3:IStore`.
    for (auto at = rest.find(extract::kWrittenIn); at != std::string_view::npos;
         at = rest.find(extract::kWrittenIn)) {
        const auto places = at + extract::kWrittenIn.size();
        const bool mark =
            at == 0 || std::string_view("<;~").find(rest[at - 1]) != std::string_view::npos;
        out += rest.substr(0, places);
        rest.remove_prefix(places);
        while (mark && !rest.empty() && rest.front() >= '0' && rest.front() <= '9') {
            const auto end = std::min(rest.find_first_of("/:"), rest.size());
            auto one = rest.substr(0, end);
            const auto row = extract::next_place(one);
            if (row < facts.defs.size()) {
                out += facts.str(facts.defs.qualified_name[row]);
            }
            out += rest.substr(end, 1);
            rest.remove_prefix(std::min(end + 1, rest.size()));
        }
    }
    out += rest;
    return out;
}

} // namespace ulsp::analysis::resolve
