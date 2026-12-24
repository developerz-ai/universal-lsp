// What the scope walk (cpp_scopes.cpp) learns at the preprocessor's lines: the
// macros a file defines and undefines, its `#if` branches, whether it is read once.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_PREPROCESSOR_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_PREPROCESSOR_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/prefix_macros.hpp"
#include "cpp_acts.hpp"
#include "cpp_regions.hpp"
#include "cpp_uses.hpp"
#include "interner.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

class CppPreprocessor {
public:
    CppPreprocessor(FileFacts& facts, std::string_view source, Interner& intern, CppUses& uses)
        : f_(facts), cpp_(facts.cpp.edit()), source_(source), intern_(intern), uses_(uses),
          guard_(include_guard(source)) {}

    /// The node of a directive, or of one of its tokens. `in_body`: in a function's.
    void read(TSNode node, Act act, bool in_body);
    /// `macros`: those the parser was not shown (parse/prefix_macros.hpp).
    void finish(std::span<const parse::MacroSpan> macros);

    /// The macro of the file's include guard.
    std::string_view guard() const { return guard_; }

private:
    void define(TSNode node);
    void call(TSNode node);
    void stray(TSNode node, bool in_body);
    void macro(TSNode name, MacroForm form, std::uint32_t end, const MacroBody& body = {});
    /// A directive that ends at `end` and may define or undefine anything.
    void unread(std::uint32_t end);
    /// A row of CppFacts::macro; `at`: where its name starts.
    void add(StrRef name, MacroForm form, std::uint32_t end, const MacroBody& body,
             std::uint32_t at);

    /// What NamespaceAliases has of macros that open and close namespaces.
    void space(std::string_view name, std::string_view target, Span statement);
    void opened(std::string_view macro, const MacroBody& body, Span statement);
    void alone(std::span<const parse::MacroSpan> macros);

    std::string_view text(TSNode node) const;

    FileFacts& f_;
    CppFacts& cpp_;
    std::string_view source_;
    Interner& intern_;
    CppUses& uses_;
    std::string_view guard_;
    CppRegions regions_;
    /// Per row of CppFacts::macro, where its name starts.
    std::vector<std::uint32_t> macro_names_;
    /// Rows of NamespaceAliases are out of order.
    bool spaces_ = false;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_PREPROCESSOR_HPP
