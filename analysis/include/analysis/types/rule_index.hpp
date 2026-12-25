// A language's type rules, indexed against its grammar: each node type's rows
// by grammar symbol, and the grammar's field ids by name — what the constraint
// generator asks for several times per node.
//
// It depends on the plugin's rules and the grammar alone, so it is built once,
// when the language's plugin loads (official_languages.cpp), and shared by
// every file and thread that infers types in that language. Immutable after
// construction: reading it takes no lock.
#ifndef ULSP_ANALYSIS_TYPES_RULE_INDEX_HPP
#define ULSP_ANALYSIS_TYPES_RULE_INDEX_HPP

#include "analysis/support/strings.hpp"
#include "analysis/types/rules.hpp"

#include <tree_sitter/api.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::types {

class RuleIndex {
public:
    /// What one node type's rows say, by where the node sits.
    struct Rows {
        /// The row outside annotations, or null.
        const NodeRule* outside = nullptr;
        /// The `annotation` row, or null.
        const NodeRule* annotation = nullptr;
    };

    /// The names a Python node gives a value where no row says so (Generator::bound_names).
    enum class Binds : std::uint8_t {
        none,
        /// `global api`, `nonlocal api`: whose the names are.
        scope,
        /// `import pkg.sub`, `from pkg import f as g`.
        imports,
        /// `case api:`, `case a | b:`, `case P(x=api):`: those that stand alone in it.
        alone,
        /// `*rest`, `case P() as p:`: the last.
        last,
    };

    /// Throws InvariantError for a null `language`.
    RuleIndex(TypeRules rules, const TSLanguage* language);
    // Holds pointers into its own rules: never copied, never moved.
    RuleIndex(const RuleIndex&) = delete;
    RuleIndex& operator=(const RuleIndex&) = delete;
    RuleIndex(RuleIndex&&) = delete;
    RuleIndex& operator=(RuleIndex&&) = delete;
    // Out of line: a TU that drops the last shared_ptr to one inlines no hash
    // table teardown (GCC -O3 then misreads another control block as this one).
    ~RuleIndex();

    const TypeRules& rules() const noexcept { return rules_; }

    /// The grammar the index was built against: infer() reads only its trees.
    const TSLanguage* language() const noexcept { return language_; }

    Rows rows(TSNode n) const;

    Binds binds(TSNode n) const;

    /// Every row of node type `type`, in the order the plugin lists them.
    /// Inline, as field_id: both are read per node on the Tier 3 kernel.
    std::span<const NodeRule* const> all_rows(std::string_view type) const {
        const auto it = by_node_.find(type);
        return it == by_node_.end() ? std::span<const NodeRule* const>{} : it->second;
    }

    /// The grammar's id for field `name`; 0 when it has none.
    TSFieldId field_id(std::string_view name) const {
        const auto it = fields_.find(name);
        return it == fields_.end() ? TSFieldId{0} : it->second;
    }

    /// Some `parameter` row is the instance (`method`): a class function
    /// without one is static, and `Self` names the class.
    bool instance_parameters() const noexcept { return instance_parameters_; }

    /// Some `parameter` row declares a member too (PHP `private Repo $repo`).
    bool property_parameters() const noexcept { return property_parameters_; }

    /// Some `binding` row reads declarators (`names` without `values`).
    bool declarator_rows() const noexcept { return declarator_rows_; }

    /// Some row is a `declarator` (C's `*p`, `p[3]`, `p(int)`).
    bool wrapping_declarators() const noexcept { return wrapping_declarators_; }

    /// Some row is a `pattern`: a loop's, a match's names take what they match apart.
    bool patterns() const noexcept { return patterns_; }

    /// Some library type hands its argument to the function that `method` is given as its
    /// argument `place`, from 1.
    bool passes(std::string_view method, std::size_t place) const {
        const auto places = passes_.find(method);
        return places != passes_.end() && place < 10 && ((places->second >> place) & 1U) != 0;
    }

    /// How many indexes this process has built: one per loaded plugin, never
    /// one per file (rule_index_test holds it).
    static std::uint64_t built() noexcept;

private:
    Rows rows_named(std::string_view type) const;

    TypeRules rules_;
    const TSLanguage* language_;
    StringMap<std::vector<const NodeRule*>> by_node_;
    /// Indexed by TSSymbol.
    std::vector<Rows> by_symbol_;
    std::vector<Binds> binds_; // empty but for Python
    StringMap<TSFieldId> fields_;
    bool instance_parameters_ = false;
    bool property_parameters_ = false;
    bool declarator_rows_ = false;
    bool wrapping_declarators_ = false;
    bool patterns_ = false;
    StringMap<std::uint32_t> passes_; // bit i: argument i
};

/// The indexed rules for `language_id`, or null: the language has no Tier 3.
/// Built with the language's plugin, loaded when one of its files is first
/// extracted (analysis/official_languages.hpp). Thread-safe; the pointer is
/// valid for the process. Throws PluginError when the plugin does not load.
const RuleIndex* builtin_rule_index(std::string_view language_id);

} // namespace ulsp::analysis::types

#endif // ULSP_ANALYSIS_TYPES_RULE_INDEX_HPP
