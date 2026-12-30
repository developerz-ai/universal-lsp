// Where the function that a value comes from has its name, and where another one has it. A call of
// `open` that nothing around it is behind leads to another file's function; what it gave is read in
// a function or a class with an `open` of its own as well, and there the resolver, which is told
// the name alone, would find that one.
#ifndef ULSP_ANALYSIS_SRC_TYPES_HIDDEN_FUNCTIONS_HPP
#define ULSP_ANALYSIS_SRC_TYPES_HIDDEN_FUNCTIONS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/types/infer.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::types {

class HiddenFunctions {
public:
    /// Asked of a script, of Python, and of a language in which a class names its members bare.
    HiddenFunctions(const FileTypes& types, const extract::FileFacts& facts)
        : types_(types), facts_(facts), in_classes_(types.rules().bare_members),
          asked_(in_classes_ || types.rules().style == Style::typescript ||
                 types.rules().style == Style::python) {}

    /// Whether another function has the name at byte `at`, where a value of `type` is read. `in`:
    /// the definition around it.
    bool in(std::uint32_t in, std::uint32_t at, TermId type);
    /// Whether it comes from one of several functions of one scope of this file.
    bool one_of_several(TermId type);

private:
    /// Where a name is seen: in a definition, kNone of the file, or in the block of a callback in
    /// it.
    struct Place {
        std::uint32_t scope = extract::kNone;
        extract::Span block{}; // empty: in all of `scope`

        friend bool operator==(const Place&, const Place&) = default;
    };

    /// What the file calls by one name and a bare name means.
    struct Named {
        std::vector<Place> having;            // but for all of the file; the innermost last
        std::vector<std::uint32_t> functions; // the scope of each that is a function
    };

    struct Function {
        const Named* named = nullptr; // null where nothing in the file has its name
        Place of;                     // the place whose it is
        bool several = false;         // which has more than one of them
    };

    /// The function that a value of `type` starts at; null for none.
    const Function* behind(TermId type);
    /// `at`: a place where the name is seen (FileTypes::callee_seen_at).
    Function function_of(std::string_view name, std::optional<std::uint32_t> at);
    /// Fills `names_`, all at once: a test file calls a function of its own in each of its tests.
    void read_names();
    /// The innermost place of the name around byte `at` in definition `def`, or the file.
    Place nearest(std::uint32_t def, std::uint32_t at, const Named& named) const;
    /// Not `Till` of what `extension Till { }` has.
    bool inside(std::uint32_t def, std::uint32_t scope) const;
    /// Whether a bare name means `def`.
    bool seen_bare(std::uint32_t def) const;

    const FileTypes& types_;
    const extract::FileFacts& facts_;
    bool in_classes_;
    bool asked_;
    bool read_ = false;      // names_, when the first is asked for
    StringMap<Named> names_; // functions_ points into it
    std::map<std::pair<std::string, std::uint32_t>, Function> functions_; // by_type_ points into it
    FlatMap<TermId, const Function*> by_type_;
};

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_SRC_TYPES_HIDDEN_FUNCTIONS_HPP
