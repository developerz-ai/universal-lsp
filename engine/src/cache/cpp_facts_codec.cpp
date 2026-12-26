#include "cpp_facts_codec.hpp"

#include "facts_checks.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

namespace ulsp::cache::detail {

using analysis::extract::FileFacts;

namespace {

/// An empty column is one zero byte: a file without a table allocates nothing for it.
constexpr std::size_t directive_count = 4;
constexpr std::size_t alias_count = 5;
constexpr std::size_t arity_count = 8;

/// Calls `table(column)` for the size column of each C++ table, then `column(column, name)` for
/// those parallel to it: the one place their order is written. The tables of FileFacts itself:
template <class Directives, class Table, class Column>
void directive_columns(Directives& directives, Table&& table, Column&& column) {
    table(directives.name);
    column(directives.statement, "namespace_directives.statement");
    column(directives.scope, "namespace_directives.scope");
    column(directives.scope_kind, "namespace_directives.scope_kind");
}

template <class Aliases, class Table, class Column>
void alias_columns(Aliases& aliases, Table&& table, Column&& column) {
    table(aliases.name);
    column(aliases.target, "namespace_aliases.target");
    column(aliases.statement, "namespace_aliases.statement");
    column(aliases.scope, "namespace_aliases.scope");
    column(aliases.scope_kind, "namespace_aliases.scope_kind");
}

/// `optional`: as `column`, for one that only C and C++ have.
template <class Arity, class Table, class Column, class Optional>
void arity_columns(Arity& arity, Table&& table, Column&& column, Optional&& optional) {
    table(arity.call);
    column(arity.passed, "arity.passed");
    table(arity.function);
    column(arity.least, "arity.least");
    column(arity.most, "arity.most");
    optional(arity.parameters, "arity.parameters");
    optional(arity.bare, "arity.bare");
    optional(arity.shape, "arity.shape");
}

template <class Cpp, class Table, class Column>
void cpp_columns(Cpp& cpp, Table&& table, Column&& column) {
    auto& usings = cpp.usings;
    table(usings.path);
    column(usings.statement, "cpp.usings.statement");
    column(usings.scope, "cpp.usings.scope");
    column(usings.scope_kind, "cpp.usings.scope_kind");
    column(usings.enumerators, "cpp.usings.enumerators");
    table(cpp.hidden.name);
    column(cpp.hidden.at, "cpp.hidden.at");
    column(cpp.hidden.scope, "cpp.hidden.scope");
    column(cpp.hidden.scope_kind, "cpp.hidden.scope_kind");
    column(cpp.hidden.type, "cpp.hidden.type");
    table(cpp.macro);
    column(cpp.macro_at, "cpp.macro_at");
    column(cpp.macro_form, "cpp.macro_form");
    column(cpp.macro_def, "cpp.macro_def");
    column(cpp.macro_makes, "cpp.macro_makes");
    table(cpp.handed.macro);
    column(cpp.handed.argument, "cpp.handed.argument");
    column(cpp.handed.to, "cpp.handed.to");
    column(cpp.handed.index, "cpp.handed.index");
    table(cpp.conditionals);
    column(cpp.condition, "cpp.condition");
    table(cpp.inline_namespaces);
    table(cpp.argument_call);
    column(cpp.argument_type, "cpp.argument_type");
    table(cpp.given.ref);
    column(cpp.given.to, "cpp.given.to");
    column(cpp.given.index, "cpp.given.index");
    table(cpp.angled);
}

std::size_t cpp_column_count() {
    std::size_t count = 0;
    const analysis::extract::CppFacts none;
    cpp_columns(none, [&](const auto&) { ++count; }, [&](const auto&, const char*) { ++count; });
    return count;
}

} // namespace

void encode_cpp(ByteWriter& out, const FileFacts& f) {
    const auto table = [&](const auto& column) { columns::put_column(out, column); };
    const auto column = [&](const auto& c, const char*) { columns::put_column(out, c); };
    directive_columns(*f.namespace_directives, table, column);
    alias_columns(*f.namespace_aliases, table, column);
    arity_columns(*f.arity, table, column, column);
    cpp_columns(*f.cpp, table, column);
}

void decode_cpp(ByteReader& in, FileFacts& f, bool include_once) {
    using analysis::extract::CppScope;
    using analysis::extract::MacroForm;
    std::size_t rows = 0;
    const auto table = [&]<class T>(std::vector<T>& column) {
        columns::get_column(in, column);
        rows = column.size();
    };
    const auto column = [&]<class T>(std::vector<T>& c, const char* name) {
        read_column(in, c, rows, name);
        if constexpr (std::is_same_v<T, CppScope>) {
            if (std::ranges::any_of(c, [](CppScope s) { return s > CppScope::block; })) {
                in.fail(std::string("column ") + name + " holds no C++ scope kind");
            }
        }
        if constexpr (std::is_same_v<T, MacroForm>) {
            if (std::ranges::any_of(c, [](MacroForm form) { return form > MacroForm::unread; })) {
                in.fail(std::string("column ") + name + " holds no form of a macro");
            }
        }
    };
    if (!in.skip_zeros(directive_count)) {
        directive_columns(f.namespace_directives.edit(), table, column);
    }
    if (!in.skip_zeros(alias_count)) {
        alias_columns(f.namespace_aliases.edit(), table, column);
    }
    const auto past = [](const std::vector<std::uint32_t>& c, std::size_t size) {
        return std::ranges::any_of(c, [size](std::uint32_t row) { return row >= size; });
    };
    if (!in.skip_zeros(arity_count)) {
        auto& arity = f.arity.edit();
        arity_columns(arity, table, column,
                      [&](auto& c, const char* name) { read_optional(in, c, rows, name); });
        if (past(arity.call, f.refs.size()) || past(arity.function, f.defs.size()) ||
            !std::ranges::is_sorted(arity.call) || !std::ranges::is_sorted(arity.function)) {
            in.fail("a count of arguments names no definition or reference row");
        }
    }
    if (include_once) {
        f.cpp.edit().include_once = true;
    }
    static const std::size_t count = cpp_column_count();
    if (in.skip_zeros(count)) {
        return;
    }
    auto& cpp = f.cpp.edit();
    cpp_columns(cpp, table, column);
    if (past(cpp.inline_namespaces, f.defs.size()) || past(cpp.argument_call, f.refs.size()) ||
        past(cpp.given.ref, f.refs.size()) || !std::ranges::is_sorted(cpp.given.ref) ||
        past(cpp.handed.macro, cpp.macro.size()) || !std::ranges::is_sorted(cpp.handed.macro) ||
        past(cpp.angled, f.imports.size()) || !std::ranges::is_sorted(cpp.angled) ||
        !std::ranges::is_sorted(cpp.argument_call)) {
        in.fail("a C++ fact names no definition, reference or import row");
    }
    check_definitions(in, cpp.macro_def, f.defs.size(), "a macro's");
    const auto& usings = cpp.usings;
    for (std::size_t row = 0; row < usings.size(); ++row) {
        const auto statement = usings.statement[row];
        const auto scope = usings.scope[row];
        if (statement.begin > statement.end || scope.begin > statement.begin ||
            statement.end > scope.end) {
            in.fail("a using-declaration lies outside its scope");
        }
    }
}

} // namespace ulsp::cache::detail
