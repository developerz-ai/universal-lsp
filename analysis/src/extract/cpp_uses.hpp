// What the scope walk (cpp_scopes.cpp) knows of a C or C++ use that the queries
// do not say: that the preprocessor reads it, whose member a designated
// initializer sets, and the uses in a macro's body, which is text to the grammar.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_USES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_USES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/prefix_macros.hpp"
#include "cpp_given.hpp"
#include "cpp_macro_bodies.hpp"
#include "cpp_types.hpp"
#include "interner.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::analysis::extract::detail {

class CppUses {
public:
    CppUses(std::string_view source, bool c) : source_(source), c_(c) {}

    /// The node of an `#if`, `#ifdef` or `#elif`: the names it asks about.
    void condition(TSNode directive);
    /// `using a::f;`, `using enum a::E;`: it names them, and reads nothing.
    void introduced(TSNode using_declaration);
    /// `#undef X`: the name, as the grammar reads it.
    void undefine(TSNode argument);
    /// `#define X`, `#define F(a, b)`: what its body uses, and makes of its arguments.
    MacroBody define(TSNode node);

    /// `f(x)`: the names it is given.
    void call(TSNode node) { given_.call(node, source_); }

    /// A function or a lambda, and a template: each before what it holds.
    void function(TSNode node);
    void templated(TSNode node);
    /// `.port` of `{.port = 80}`.
    void designator(TSNode node);
    /// `size_` of `Box(int n) : size_(n) {}`.
    void initializer(TSNode node);
    /// `struct node *`, C only: `node` is a tag, whatever typedef is called that.
    void tagged(TSNode specifier);
    /// `struct D : B<T>` in a template of `T`: a base that names one of its parameters.
    void dependent_bases(TSNode specifier);
    /// The macros the parser was not shown (prefix_macros.hpp).
    void prefixes(std::span<const parse::MacroSpan> macros);
    /// `offsetof(struct s, m)`.
    void offset_of(TSNode node);

    /// Rows for the names in macro bodies, in document order. Before any table
    /// that holds reference rows.
    void insert(FileFacts& facts, Interner& intern);
    /// Contexts and receivers. `guard`: the include guard's macro, which nobody uses.
    void finish(FileFacts& facts, Interner& intern, std::string_view guard);

    /// CppFacts::given, once no reference row comes or goes any more.
    void given(FileFacts& facts, Interner& intern) { given_.finish(facts, intern); }

    /// Calls `fn(name's first byte, expression)` for each member whose value the
    /// syntax tells (cpp_types.hpp). C++: C has them from finish().
    template <class Fn>
    void typed(Fn&& fn) const {
        for (const auto& member : members_) {
            if (!member.on.empty()) {
                fn(member.at, member.on);
            }
        }
    }

private:
    /// What the names between two places are used as; `import`: as nothing.
    struct Asked {
        std::uint32_t begin;
        std::uint32_t end;
        RefContext as;
    };

    struct Member {
        std::uint32_t at;
        std::string on; // cpp_types.hpp's expression; empty: not told
        std::string_view receiver = "?";
        bool path = false;
    };

    struct Define {
        std::uint32_t name; // the macro's name, which finds its definition row
        std::vector<MacroUse> uses;
    };

    struct Function {
        std::uint32_t end;
        TSNode node;
    };

    struct Template {
        std::uint32_t end;
        std::vector<std::string_view> parameters;
    };

    /// Drops those that end before `at`.
    void leave_functions(std::uint32_t at);
    void leave_templates(std::uint32_t at);

    Tags tags() const { return c_ ? Tags::apart : Tags::dropped; }

    std::string_view source_;
    bool c_;
    std::vector<Asked> asked_;
    std::vector<Member> members_;
    const void* designated_ = nullptr; // the `.a.b = 1` last read
    // Around what is being read, innermost last; what has ended is dropped when asked.
    std::vector<Function> functions_;
    std::vector<Template> templates_;
    std::unordered_map<std::string_view, std::uint32_t> parameters_; // how many of them have it
    std::vector<Define> defines_;
    std::vector<Span> dependent_; // the bases
    CppGivenNames given_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_USES_HPP
