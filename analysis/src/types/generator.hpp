// Constraint generation: one walk over a tree, reading each node through
// its type rule (rules.hpp). Scopes and let-generalization live here; the
// solver only sees terms and constraints.
//
// Recursion follows the tree and is capped at kMaxNodeDepth: a deeper
// subtree is unknown, so no input overflows the stack.
#ifndef ULSP_ANALYSIS_SRC_TYPES_GENERATOR_HPP
#define ULSP_ANALYSIS_SRC_TYPES_GENERATOR_HPP

#include "analysis/types/infer.hpp"

#include <optional>
#include <string>

namespace ulsp::analysis::types::detail {

inline constexpr int kMaxNodeDepth = 200;

class Generator {
public:
    Generator(const TypeRules& rules, std::string_view source, Solver& solver,
              std::vector<Site>& sites, const std::stop_token& stop);

    /// Walks the tree from `root`; false when cancelled.
    bool run(TSNode root);

private:
    struct Binding {
        TermId type = 0;
        bool annotated = false;
        std::optional<Scheme> scheme;
    };

    struct Scope {
        StringMap<Binding> names;
        StringMap<bool> type_params;
    };

    struct Fn {
        TermId result = 0;
        bool annotated = false;
    };

    // generator.cpp: statements, declarations, functions, classes.
    void visit(TSNode n, int depth);
    void children(TSNode n, int depth);
    void hoist(TSNode block, int depth);
    void binding(TSNode n, const NodeRule& r, int depth);
    void bind_target(TSNode target, TermId value, TermId annotated, bool declare, int depth);
    void declare_unknown(TSNode pattern, int depth);
    void named_function(TSNode n, const NodeRule& r, int depth);
    TermId function(TSNode n, const NodeRule& r, TermId self, int depth, TermId* result);
    void parameters(TSNode list, std::vector<TermId>& out, int depth);
    void klass(TSNode n, const NodeRule& r, int depth);
    void class_member(TSNode m, Sym klass, int depth);
    void find_metatable_classes(TSNode root);

    // expressions.cpp
    TermId expr(TSNode n, int depth);
    TermId annotation(TSNode n, int depth);
    TermId identifier(TSNode n);
    TermId member(TSNode n, const NodeRule& r, int depth, TermId* object);
    TermId call(TSNode n, const NodeRule& r, int depth);
    TermId construct(TSNode n, const NodeRule& r, int depth);
    TermId record(TSNode n, const NodeRule& r, int depth);
    TermId table(TSNode n, const NodeRule& r, int depth);
    TermId operation(TSNode n, int depth);

    // Helpers.
    const NodeRule* rule(TSNode n) const;
    std::string_view text(TSNode n) const;
    TSNode field(TSNode n, const std::string& name) const;
    std::vector<TSNode> named(TSNode n) const;
    Provenance why(TSNode n, std::string_view rule) const;
    void equal(TermId a, TermId b, TSNode at, std::string_view rule);
    void flows(TermId a, TermId b, TSNode at, std::string_view rule);
    void site(TSNode n, SiteKind kind, TermId type);
    Binding* lookup(std::string_view name);
    bool type_param(std::string_view name) const;
    void declare(std::string_view name, Binding b);
    void push_scope(TSNode type_params);

    void pop_scope() { scopes_.pop_back(); }

    bool cancelled();
    /// The type `self` has in `function T:m()`: the class instance when `T`
    /// is a metatable class, else `T` itself.
    TermId self_of(TSNode object, TermId object_type);

    const TypeRules& rules_;
    std::string_view source_;
    Solver& solver_;
    TypeStore& store_;
    std::vector<Site>& sites_;
    const std::stop_token& stop_;
    bool cancelled_ = false;
    std::uint32_t visited_ = 0;

    StringMap<std::vector<const NodeRule*>> by_node_;
    StringMap<bool> metatable_classes_;
    std::vector<Scope> scopes_;
    std::vector<Fn> fns_;
    /// The `this` of the innermost class member being generated, or kNoId.
    std::vector<TermId> self_;
};

} // namespace ulsp::analysis::types::detail

#endif // ULSP_ANALYSIS_SRC_TYPES_GENERATOR_HPP
