// The locals of one file for an editor: every variable and parameter its
// locals query declares, and every place that means it. What LocalsIndex
// answers for one name, worked out for all of them.
//
// Borrows the source text and the query: must not outlive either.
#ifndef ULSP_ANALYSIS_PARSE_LOCAL_NAMES_HPP
#define ULSP_ANALYSIS_PARSE_LOCAL_NAMES_HPP

#include "analysis/parse/locals.hpp"
#include "analysis/parse/pattern_fields.hpp"

#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

class LocalNames {
public:
    static constexpr std::uint32_t kNoVariable = std::numeric_limits<std::uint32_t>::max();

    /// `names_query` is Language::names_query(): the locals query with all its patterns.
    static LocalNames build(const CompiledQuery& names_query, TSNode root, std::string_view source,
                            const RunOptions& options, RunResult& result);

    /// A name read, written or declared as a value, or as a type that may be a parameter.
    struct Use {
        std::string_view name;
        std::uint32_t position = 0;
        /// Into variables(); kNoVariable: no local (a definition elsewhere, a builtin, a mistake).
        std::uint32_t variable = kNoVariable;
        bool write = false;
        /// What a rename writes here, once `{old}` and `{new}` are filled in; empty: the
        /// new name. `{ total }` is a key and a variable: `{old}: {new}`.
        std::string_view rename;

        std::uint32_t end() const noexcept {
            return position + static_cast<std::uint32_t>(name.size());
        }
    };

    /// A type parameter is one too: of the types, whatever value has its name.
    struct Variable {
        std::string_view name;
        /// Where it is declared: its first definition.
        std::uint32_t position = 0;
        /// Into LocalsIndex::scopes().
        std::uint32_t scope = 0;
        bool file_scope = false;
        /// A member of something as well, which other files may use:
        /// `constructor(private store: Store)`.
        bool member = false;
        /// A parameter that callers may name: `total(items=all)`.
        bool labelled = false;
        /// Its declaration reads the name of the scope around: Swift's `if let total {`.
        bool from_outer = false;
        /// That name's variable; kNoVariable when no scope around has one.
        std::uint32_t outer = kNoVariable;
    };

    /// A name that is no local but a member of the type `of`: JSX's `<p>` is `p` of
    /// `IntrinsicElements`.
    struct Member {
        std::string_view name;
        std::uint32_t position = 0;
        std::string_view of;

        std::uint32_t end() const noexcept {
            return position + static_cast<std::uint32_t>(name.size());
        }
    };

    /// A name that may mean a local, or something else of that name.
    struct Name {
        std::string_view name;
        std::uint32_t position = 0;
    };

    const LocalsIndex& index() const noexcept { return index_; }

    /// By position.
    std::span<const Use> uses() const noexcept { return uses_; }

    /// By position.
    std::span<const Variable> variables() const noexcept { return variables_; }

    /// `sizes{total: 1}`: the field or the variable, by position.
    std::span<const Name> unsure() const noexcept { return unsure_; }

    /// `f(total=1)`: a parameter of what is called, by position.
    std::span<const Name> labels() const noexcept { return labels_; }

    /// By position.
    std::span<const Member> members() const noexcept { return members_; }

    /// The member `offset` is in or right behind, or null.
    const Member* member_at(std::uint32_t offset) const;

    /// The names that patterns take values apart by.
    const PatternFields& fields() const noexcept { return fields_; }

    /// The use `offset` is in or right behind, or null.
    const Use* at(std::uint32_t offset) const;

    /// The variables a name written at `offset` could mean, the nearest scope's
    /// first; one hidden by a nearer one of its name is not there.
    std::vector<std::uint32_t> visible(std::uint32_t offset) const;

private:
    explicit LocalNames(LocalCaptures& captures);

    LocalsIndex index_;
    std::vector<Use> uses_;
    std::vector<Variable> variables_;
    std::vector<Name> unsure_;
    std::vector<Name> labels_;
    std::vector<Member> members_;
    PatternFields fields_;
};

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_LOCAL_NAMES_HPP
