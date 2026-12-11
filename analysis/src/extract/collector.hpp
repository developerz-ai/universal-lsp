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
    namespace_alias_name,
    namespace_alias_target,
    inline_namespace_name,
    inline_namespace_inline_keyword,
    using_enum_target,
    class_using_target,
    using_directive_namespace,
    namespace_using_declaration,
    block_using_namespace,
    block_using_target,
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
        TSNode using_namespace_target{}; // for `using namespace foo;`
        TSNode using_decl_target{};      // for `using foo::bar;`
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
    std::pmr::vector<RawImportPiece> imports_;
    std::pmr::vector<RawTest> tests_;
    std::pmr::vector<RawLiteral> literals_;
    /// `@scope.file` regions: definitions inside them get Visibility::file.
    std::pmr::vector<Span> file_scopes_;

    // C++ namespace constructs
    struct RawNamespaceAlias {
        TSNode alias_name;
        TSNode target_namespace;
        TSNode statement;
    };

    struct RawInlineNamespace {
        TSNode namespace_name;
        TSNode inline_keyword;
        TSNode statement;
    };

    struct RawUsingEnum {
        TSNode enum_name;
        TSNode statement;
        TSNode scope; // class/enum scope
    };

    struct RawClassScopeUsingDecl {
        TSNode target_name;
        TSNode statement;
        TSNode scope; // class scope
    };

    struct RawBlockScopeUsing {
        TSNode scope; // block scope (compound_statement)
        TSNode name_space;
        TSNode statement;
        bool is_declaration; // true = using declaration, false = using directive
    };

    std::pmr::vector<RawNamespaceAlias> namespace_aliases_;
    std::pmr::vector<RawInlineNamespace> inline_namespaces_;
    std::pmr::vector<RawUsingEnum> using_enums_;
    std::pmr::vector<RawClassScopeUsingDecl> class_scope_using_;
    std::pmr::vector<RawBlockScopeUsing> block_scope_usings_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_COLLECTOR_HPP
