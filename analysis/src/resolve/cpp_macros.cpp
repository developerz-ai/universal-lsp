// Which macro a C or C++ name is, where it stands: the `#define` and `#undef`
// lines the translation unit reads before it, in that order. A macro is replaced
// before any scope is looked at.
#include "cpp_lookup.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::MacroForm;
using extract::RefContext;

CppMacros CppLookup::macros_at(Sid name, RefContext context, const From& at) const {
    const auto lines = ws_.cpp_names.by_name(name, CppName::Kind::macro);
    if (lines.empty()) {
        return {};
    }

    struct Line {
        TuPoint point;
        CppName name;
        SymRef macro;
        MacroForm form;
        std::uint32_t offset;
    };

    std::vector<Line> read;
    const auto add = [&](std::span<const CppName> some) {
        for (const auto& e : some) {
            ++ws_.candidates_examined;
            const auto& cpp = *rec(e.file).surface().cpp;
            const auto offset = cpp.macro_at[e.row];
            if (!excluded(e.file, offset, at)) {
                for (const auto point : unit_->tu.reads(e.file, offset, at.point)) {
                    read.push_back({.point = point,
                                    .name = e,
                                    .macro = {e.file, cpp.macro_def[e.row]},
                                    .form = cpp.macro_form[e.row],
                                    .offset = offset});
                }
            }
        }
    };
    add(lines);
    if (read.empty()) {
        return {};
    }
    if (unit_->opaque) { // MacroForm::unread, which has no name
        add(ws_.cpp_names.by_name(ws_.strings.intern(""), CppName::Kind::macro));
    }
    std::ranges::stable_sort(read, {}, &Line::point);

    // Whether every build reads `line`; what `#ifndef X` holds is read where X is no macro yet.
    std::optional<std::array<std::uint32_t, 3>> itself;
    const auto certain = [&](const Line& line) {
        if (!in_conditional(line.macro.file, line.offset, at)) {
            return true;
        }
        if (!itself) {
            itself = extract::cpp_unless_defined(ws_.strings.str(name));
        }
        return !in_conditional(line.macro.file, line.offset, at, *itself);
    };
    std::vector<Line> live;
    CppMacros out;
    bool defined = false; // it is a macro whatever the `#if`s say
    for (const auto& line : read) {
        const bool fallback =
            line.form == MacroForm::default_object || line.form == MacroForm::default_function;
        if (fallback && defined && !out.unread) {
            continue;
        }
        const bool sure = certain(line);
        if (line.form == MacroForm::unread) {
            // Under an `#if` it is taken as an `#undef` there is: most builds have none.
            out.unread = out.unread || (sure && !live.empty());
            continue;
        }
        if (sure && !fallback) {
            live.clear();
            out.unread = false;
        }
        if (line.form == MacroForm::undefined) {
            defined = defined && !sure;
            continue;
        }
        defined = defined || sure;
        live.push_back(line);
    }
    FlatSet<std::uint64_t> added; // a header read twice says each again
    for (const auto& line : live) {
        // `F` with no `(` after it is not the macro `F(x)`.
        const bool function =
            line.form != MacroForm::object && line.form != MacroForm::default_object;
        out.lines.push_back(line.name);
        out.expands =
            out.expands || !function || context == RefContext::call || context == RefContext::macro;
        if (line.macro.def != extract::kNone &&
            added.insert((std::uint64_t{line.macro.file} << 32U) | line.macro.def).second) {
            out.targets.push_back(line.macro);
        }
    }
    out.defined = defined;
    out.decided =
        defined && !out.unread && out.expands && out.targets.size() == 1 && unit_->tu.complete();
    return out;
}

} // namespace ulsp::analysis::resolve
