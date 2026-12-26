// What a macro makes of a name in its argument. In C and C++ `GET(p, port)` may be
// `p->port`: a word of the file, and no use of whatever the scopes around have called
// that. What each macro does is told by its body (CppFacts::macro_makes).
#include "cpp_lookup.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <tuple>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::MacroArgument;
using extract::MacroForm;
using extract::RefContext;

Outcome Lookup::cpp_given(std::uint32_t ref) {
    const auto& refs = facts_.refs;
    const auto& given = facts_.cpp->given;
    const auto row = std::ranges::lower_bound(given.ref, ref);
    if (row == given.ref.end() || *row != ref || cpp_unheard(consult(facts_.str(refs.name[ref])))) {
        return resolve_reference(ref);
    }
    const auto i = static_cast<std::size_t>(row - given.ref.begin());
    auto to = facts_.str(given.to[i]);
    const bool rooted = to.starts_with("::");
    to.remove_prefix(rooted ? 2 : 0);
    const auto macro = consult(to);
    if (ws_.cpp_names.by_name(macro, CppName::Kind::macro).empty()) {
        return resolve_reference(ref); // a function
    }
    const auto enclosing = refs.enclosing[ref];
    // In the body of a macro: replaced where that one is used, so whatever the unit has by then.
    const bool in_macro =
        enclosing != extract::kNone && facts_.defs.kind[enclosing] == extract::DefKind::macro;
    at_ = in_macro ? extract::kNone : refs.range[ref].bytes.begin;
    const auto macros =
        cpp().macros(macro, RefContext::call, {.offset = at_, .enclosing = enclosing});
    const bool function = !macros.defined && cpp_calls_function(macro, enclosing);
    if (macros.lines.empty() && function) {
        return resolve_reference(ref);
    }
    auto made = cpp_makes(macro, given.index[i]);
    if (function && made != MacroArgument::itself) {
        made.reset(); // the macro is there under an `#if`
    }
    if (made == MacroArgument::other) {
        return Outcome::park();
    }
    // `::CALL(close(fd))` is `::close(fd)` too, where CALL gives what it is given.
    const bool global = made == MacroArgument::global || (rooted && given.index[i] == 0);
    if (made && global && self_.language == "cpp") {
        return cpp_path("::", facts_.str(refs.name[ref]), refs.context[ref], enclosing);
    }
    auto o = resolve_reference(ref);
    if (!made) {
        o.demote();
    }
    return o;
}

/// The scopes at `at_` have something called `name` that `name(` calls.
bool Lookup::cpp_calls_function(Sid name, std::uint32_t enclosing) {
    // `passed_` is what the reference itself passes, when that is a call.
    const auto passed = std::exchange(passed_, std::nullopt);
    const auto o = cpp_in_scope(ws_.strings.str(name), RefContext::call, enclosing, extract::kNone);
    passed_ = passed;
    return o.kind != Outcome::Kind::none;
}

/// How many lines of this file that say which macros there are stand above `at_`: between
/// two of them a name is the same macro everywhere.
std::uint32_t Lookup::cpp_macro_stretch() {
    if (!cpp_kept_.macro_lines) {
        auto& lines = cpp_kept_.macro_lines.emplace(facts_.cpp->macro_at);
        for (const auto& range : facts_.imports.range) {
            lines.push_back(range.bytes.begin);
        }
        for (const auto branch : facts_.cpp->conditionals) {
            lines.push_back(branch.begin);
            lines.push_back(branch.end);
        }
        std::ranges::sort(lines);
    }
    return static_cast<std::uint32_t>(std::ranges::upper_bound(*cpp_kept_.macro_lines, at_) -
                                      cpp_kept_.macro_lines->begin());
}

std::optional<MacroArgument> Lookup::cpp_makes(Sid macro, std::uint32_t index, int depth) {
    constexpr int furthest = 64; // the stack: a longer chain is not known to do anything
    const auto all = ws_.cpp_names.by_name(macro, CppName::Kind::macro);
    if (all.empty()) {
        return MacroArgument::itself; // a function
    }
    if (depth == furthest) {
        return std::nullopt;
    }
    // Asked for again on the way, it is itself: no macro is replaced in what it makes.
    const std::tuple question{macro, index, cpp_macro_stretch()};
    if (const auto [known, first] = cpp_kept_.made.try_emplace(question, MacroArgument::itself);
        !first) {
        return known->second;
    }
    auto macros = cpp().macros(macro, RefContext::call, {.offset = at_});
    const bool function = !macros.defined && cpp_calls_function(macro, extract::kNone);
    bool sure = !macros.unread;
    if (macros.lines.empty() && !function) {
        // Nothing here says what it is: a macro the unit is not seen to read, or a function
        // of a library.
        sure = false;
        std::ranges::copy_if(all, std::back_inserter(macros.lines), [&](const CppName& e) {
            ++ws_.candidates_examined;
            return rec(e.file).surface().cpp->macro_form[e.row] != MacroForm::undefined;
        });
    }
    auto out = std::optional(MacroArgument::itself);
    bool any = function;
    for (const auto& line : macros.lines) {
        const auto& facts = rec(line.file).surface();
        auto made = std::optional(extract::macro_argument(facts.cpp->macro_makes[line.row], index));
        if (made == MacroArgument::handed) {
            made = cpp_hands(facts, line.row, index, depth);
        }
        if (any && made != out) {
            out.reset();
            break;
        }
        out = made;
        any = true;
    }
    if (!sure && out != MacroArgument::itself) {
        out.reset();
    }
    cpp_kept_.made.insert_or_assign(question, out);
    return out;
}

std::optional<MacroArgument> Lookup::cpp_hands(const extract::FileFacts& facts, std::uint32_t row,
                                               std::uint32_t index, int depth) {
    const auto& handed = facts.cpp->handed;
    const auto rows = std::ranges::equal_range(handed.macro, row);
    auto first = static_cast<std::size_t>(rows.begin() - handed.macro.begin());
    const auto last = first + rows.size();
    // `...` hands on every argument after it.
    std::uint32_t argument = 0;
    for (auto i = first; i < last; ++i) {
        argument = handed.argument[i] <= index ? handed.argument[i] : argument;
    }
    std::optional<MacroArgument> out;
    for (bool any = false; first < last; ++first) {
        ++ws_.candidates_examined;
        if (handed.argument[first] != argument) {
            continue;
        }
        const auto made = cpp_makes(consult(facts.str(handed.to[first])),
                                    handed.index[first] + (index - argument), depth + 1);
        if (made == MacroArgument::itself) {
            return made; // one use of it as it is is enough
        }
        out = any && made != out ? std::nullopt : made;
        any = true;
    }
    return out;
}

} // namespace ulsp::analysis::resolve
