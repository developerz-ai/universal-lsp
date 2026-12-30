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

    /// Whether definition `in`, which reads a value of `type`, sees another function by the name.
    bool in(std::uint32_t in, TermId type);
    /// Whether it comes from one of several functions of one scope of this file.
    bool one_of_several(TermId type);

private:
    struct Function {
        std::vector<std::uint32_t> having; // the definitions that have one of the name
        std::uint32_t of = extract::kNone; // the one of those whose it is; kNone: the file's
        bool several = false;              // which has more than one of them
    };

    /// The function that a value of `type` starts at; null for none.
    const Function* behind(TermId type);
    /// `at`: a place where the name is seen (FileTypes::callee_seen_at).
    Function function_of(std::string_view name, std::optional<std::uint32_t> at) const;
    /// The nearest definition around `def`, or it itself, that is in `having`.
    std::uint32_t nearest(std::uint32_t def, const std::vector<std::uint32_t>& having) const;
    /// Not `Till` of what `extension Till { }` has.
    bool inside(std::uint32_t def, std::uint32_t scope) const;
    /// Whether a bare name means `def` in definition `scope`, which has it.
    bool seen_bare(std::uint32_t def, std::uint32_t scope) const;

    const FileTypes& types_;
    const extract::FileFacts& facts_;
    bool in_classes_;
    bool asked_;
    std::map<std::pair<std::string, std::uint32_t>, Function> functions_; // by_type_ points into it
    FlatMap<TermId, const Function*> by_type_;
};

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_SRC_TYPES_HIDDEN_FUNCTIONS_HPP
