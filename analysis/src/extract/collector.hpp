// Accumulates raw query matches (arena-allocated scratch) and finalizes them
// into a FileFacts: dedup, document order, outline parents, qualified names,
// ordinals, reference contexts and enclosing definitions.
//
// Raw records hold TSNodes: every tree they came from must outlive finalize().
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_COLLECTOR_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_COLLECTOR_HPP

#include "analysis/extract/file_facts.hpp"

#include <memory_resource>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

enum class RoleKind : std::uint8_t {
    none,
    name,
    name_path,
    doc,
    qualifier,
    def,
    ref,
    ref_class,
    ref_parameter_read,
    parameter,
    parameter_list,
    package,
    import,
    import_reexport,
    import_namespace,
    import_source,
    import_name,
    import_wildcard,
    test,
    test_suite,
    literal,
    file_scope,
};

/// A declared parameter's name, its parameter list, and whether its shape can
/// take a keyword (`*args` and `**kwargs` cannot).
struct RawParam {
    TSNode name{};
    TSNode list{};
    bool keyword_shape = false;
};

struct Role {
    RoleKind kind = RoleKind::none;
    DefKind def_kind = DefKind::function;
    RefContext context = RefContext::call;
    /// literal label, or ".absolute" on a qualifier (a view into the capture name).
    std::string_view label;
};

/// One role per capture id of `query`.
std::pmr::vector<Role> roles_for(const parse::CompiledQuery& query,
                                 std::pmr::memory_resource* scratch);

class Collector {
public:
    Collector(std::string_view source, std::pmr::memory_resource* scratch);

    /// `from_rules`: the match came from the language's facts query, which
    /// overrides tags.scm on the kind of a definition both report.
    void add(const parse::Match& match, std::span<const Role> roles, const ExtractionRules& rules,
             bool from_rules);

    /// `receivers`: the host language's, for receivers and bindings.
    FileFacts finalize(std::string language, const ReceiverRules& receivers) &&;

private:
    struct RawDef {
        DefKind kind;
        TSNode node;
        TSNode name;
        TSNode qualifier;      // may be null
        TSNode qualifier_more; // a second @qualifier, joined after the first; may be null
        Span doc;
        const ExtractionRules* rules;
        bool from_rules;
        bool absolute; // @qualifier.absolute: the qualifier is not under the enclosing def
        bool prefix;   // @qualifier.prefix: the qualifier goes before the enclosing def's name
        bool targets;  // @qualifier.targets: emit one definition per list element
        bool section;  // @definition.module.section: following siblings are in the module
    };

    struct RawRef {
        RefContext context;
        TSNode name;
    };

    struct RawImportPiece {
        TSNode statement;
        TSNode source; // null when the piece only carries a name
        TSNode name;   // null when the piece only carries the spec
        bool reexport = false;
        bool wildcard = false; // `a.b.*`: the spec gets `.*`
        bool namespace_directive = false;
    };

    struct RawTest {
        TestKind kind;
        TSNode node;
        TSNode name; // may be null
    };

    struct RawLiteral {
        std::string_view label;
        TSNode node;
    };

    TSNode package_{};
    std::string_view source_;
    std::pmr::memory_resource* scratch_;
    std::pmr::vector<RawDef> defs_;
    std::pmr::vector<RawRef> refs_;
    std::pmr::vector<RawParam> params_; // @parameter + @parameter.list
    std::pmr::vector<RawImportPiece> imports_;
    std::pmr::vector<RawTest> tests_;
    std::pmr::vector<RawLiteral> literals_;
    /// `@scope.file` regions: definitions inside them get Visibility::file.
    std::pmr::vector<Span> file_scopes_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_COLLECTOR_HPP
