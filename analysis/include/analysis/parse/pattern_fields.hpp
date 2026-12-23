// The names a pattern takes a value apart by, as an editor asks for them: `path` in
// `const { path: where } = route` is a field of what `route` is, whatever it binds.
#ifndef ULSP_ANALYSIS_PARSE_PATTERN_FIELDS_HPP
#define ULSP_ANALYSIS_PARSE_PATTERN_FIELDS_HPP

#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

/// Where a field is read from, and the way there: `{ base: { url } } = make()` reads `url`
/// by the names `base`, `url` from the value `make()`.
struct FieldPath {
    enum class From : std::uint8_t {
        nothing, // the pattern does not say what it takes apart, or the facts have it (Rust)
        type,    // text[begin, end) is the type of it
        value,   // text[begin, end) is it
    };
    From from = From::nothing;
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    std::vector<std::string_view> names; // outermost first; the field itself is the last
};

class PatternFields {
public:
    static constexpr std::uint32_t kNoPattern = std::numeric_limits<std::uint32_t>::max();

    /// `@local.field`; `pattern`: where the `@local.field.in` around it starts.
    void add_field(std::string_view name, std::uint32_t position, std::uint32_t pattern) {
        fields_.push_back({name, position, pattern});
    }

    /// `@local.fields.of` and `@local.fields.type`: what the pattern at `pattern` takes apart.
    void add_source(std::uint32_t pattern, FieldPath::From from, std::uint32_t begin,
                    std::uint32_t end) {
        sources_.push_back({pattern, from, kNoPattern, begin, end});
    }

    /// `@local.fields.key`: the pattern at `pattern` takes apart the field at `position`.
    void add_nested(std::uint32_t pattern, std::uint32_t position) {
        sources_.push_back({pattern, FieldPath::From::nothing, position, 0, 0});
    }

    /// Once, after the last add_.
    void sort();

    /// What the field named at `position` is read by; nullopt when no field is there.
    std::optional<FieldPath> at(std::uint32_t position) const;

private:
    struct Field {
        std::string_view name;
        std::uint32_t position = 0;
        std::uint32_t pattern = kNoPattern;
    };

    struct Source {
        std::uint32_t pattern = 0;
        FieldPath::From from = FieldPath::From::nothing;
        std::uint32_t field = kNoPattern; // of the pattern around, when it is one
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
    };

    const Field* field(std::uint32_t position) const;

    std::vector<Field> fields_;   // by position
    std::vector<Source> sources_; // by pattern, a type before a value
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_PATTERN_FIELDS_HPP
