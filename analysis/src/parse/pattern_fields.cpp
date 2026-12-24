#include "analysis/parse/pattern_fields.hpp"

#include <algorithm>
#include <tuple>

namespace ulsp::analysis::parse {

void PatternFields::sort() {
    std::ranges::sort(fields_, {}, &Field::position);
    const auto rank = [](const Source& s) {
        return std::tuple(s.pattern, s.from == FieldPath::From::nothing, s.from);
    };
    std::ranges::sort(sources_, {}, rank);
}

const PatternFields::Field* PatternFields::field(std::uint32_t position) const {
    const auto found = std::ranges::lower_bound(fields_, position, {}, &Field::position);
    return found == fields_.end() || found->position != position ? nullptr : &*found;
}

std::optional<FieldPath> PatternFields::at(std::uint32_t position) const {
    const Field* named = field(position);
    if (named == nullptr) {
        return std::nullopt;
    }
    FieldPath out;
    // A pattern stands in the one its field is of, which starts before it: this ends.
    while (named != nullptr) {
        out.names.push_back(named->name); // the innermost first, until the end
        const auto source =
            std::ranges::lower_bound(sources_, named->pattern, {}, &Source::pattern);
        if (source == sources_.end() || source->pattern != named->pattern) {
            break;
        }
        if (source->field == kNoPattern) {
            out.from = source->from;
            out.begin = source->begin;
            out.end = source->end;
            break;
        }
        named = source->field < named->position ? field(source->field) : nullptr;
    }
    std::ranges::reverse(out.names);
    return out;
}

} // namespace ulsp::analysis::parse
