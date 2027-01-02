// Which definition of one text of a file is one of another text of it: what every edge of the index
// needs, which is of a definition as it was indexed, to be said of the document that is open.
#include "analysis/extract/arity.hpp"
#include "analysis/extract/rules.hpp"
#include "engine/index/symbol_parts.hpp"
#include "lsp/navigation.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::lsp::detail {
namespace {

struct Identity {
    std::string_view qualified_name;
    analysis::extract::DefKind kind;
    std::uint32_t ordinal;

    friend bool operator==(const Identity&, const Identity&) = default;
};

Identity identity(const FileFacts& facts, std::uint32_t def) {
    return {facts.str(facts.defs.qualified_name[def]), facts.defs.kind[def],
            facts.defs.ordinal[def]};
}

/// def_like() by the identity alone.
std::uint32_t def_at_place(const FileFacts& from, std::uint32_t def, const FileFacts& in) {
    const Identity want = identity(from, def);
    const auto count = static_cast<std::uint32_t>(in.defs.size());
    // From where it was: an edit moves it by the few that it adds or takes away above it, and who
    // asks of a thousand definitions goes through no thousand for each.
    for (std::uint32_t away = 0; away <= std::max(def, count); ++away) {
        if (away <= def && def - away < count && identity(in, def - away) == want) {
            return def - away;
        }
        if (def + away < count && identity(in, def + away) == want) {
            return def + away;
        }
    }
    return kNone;
}

/// Whether `def` is called on its type: `static open()` and `open()` are two methods, and no
/// overloads of one another. In C and C++ the word says something else, or what Taken has tells.
bool on_its_type(const FileFacts& facts, std::uint32_t def) {
    return facts.language != "c" && facts.language != "cpp" &&
           (facts.defs.modifiers[def] & analysis::extract::modifier::static_) != 0;
}

/// The first of the name and the kind of `def`, up from there: those of one name stand together.
std::uint32_t first_of_its_name(const FileFacts& facts, std::uint32_t def) {
    Identity want = identity(facts, def);
    want.ordinal = 0;
    while (def > 0 && identity(facts, def) != want) {
        --def;
    }
    return def;
}

/// The one of `in` that comes as `def` does among those of its full name and its kind that are
/// called on the type as it is, or on an instance; `placed`, where there is one, has its ordinal
/// there. kNone: there are not as many.
std::uint32_t in_its_row(const FileFacts& from, std::uint32_t def, const FileFacts& in,
                         std::uint32_t placed) {
    const Identity want = identity(from, def);
    const bool on_type = on_its_type(from, def);
    const auto alike = [&](const FileFacts& facts, std::uint32_t d) {
        const Identity each = identity(facts, d);
        return each.kind == want.kind && each.qualified_name == want.qualified_name &&
               on_its_type(facts, d) == on_type;
    };
    std::uint32_t before = 0;
    for (std::uint32_t d = first_of_its_name(from, def); d < def; ++d) {
        before += alike(from, d) ? 1U : 0U;
    }
    for (std::uint32_t d = placed == kNone ? 0 : first_of_its_name(in, placed); d < in.defs.size();
         ++d) {
        if (alike(in, d) && before-- == 0) {
            return d;
        }
    }
    return kNone;
}

/// The one of `in` that has the place of `def` among those of its name. A `static open()` that was
/// typed above `open()` has taken none of it, nor does `open()` have that of one that is gone.
std::uint32_t placed_as(const FileFacts& from, std::uint32_t def, const FileFacts& in) {
    const auto placed = def_at_place(from, def, in);
    const bool same = placed != kNone && on_its_type(from, def) == on_its_type(in, placed);
    if (same && from.defs.ordinal[def] == 0) {
        return placed; // the first of its name, as nearly all are
    }
    if (const auto own = in_its_row(from, def, in, placed); own != kNone || same) {
        return own;
    }
    // It was made one of the other sort, where that is not what another of `from` was.
    return placed == kNone || in_its_row(in, placed, from, kNone) != kNone ? kNone : placed;
}

/// What tells a definition from another of its name: how it is called as its facts say it, else how
/// many arguments it takes, and in C and C++ of which types and whether its body is there, or it is
/// declared alone. Nothing where none of them does.
struct Taken {
    std::string_view called_with;
    std::uint8_t least = 0;
    std::uint8_t most = 0;
    analysis::extract::CppTypes types = 0;
    bool body = false;

    friend bool operator==(const Taken&, const Taken&) = default;
};

std::optional<Taken> taken(const FileFacts& facts, std::uint32_t def) {
    if (const auto said = facts.called_with(def); !said.empty()) {
        return Taken{.called_with = said};
    }
    const auto& arity = *facts.arity;
    const auto at = std::ranges::lower_bound(arity.function, def);
    if (at == arity.function.end() || *at != def) {
        return std::nullopt;
    }
    const auto row = static_cast<std::size_t>(at - arity.function.begin());
    // Of C# and Kotlin the same column says something else.
    const bool cpp = facts.language == "c" || facts.language == "cpp";
    return Taken{.called_with = {},
                 .least = arity.least[row],
                 .most = arity.most[row],
                 .types = arity.types(row),
                 .body = cpp && (arity.shape[row] & analysis::extract::cpp_shape::body) != 0};
}

/// What has one full name, one kind and the same parameters.
struct Alike {
    explicit Alike(const FileFacts& facts, std::uint32_t def)
        : name(identity(facts, def).qualified_name), kind(facts.defs.kind[def]),
          takes(taken(facts, def)) {}

    bool operator()(const FileFacts& facts, std::uint32_t def) const {
        return facts.defs.kind[def] == kind && facts.str(facts.defs.qualified_name[def]) == name &&
               taken(facts, def) == takes;
    }

    std::string_view name;
    analysis::extract::DefKind kind;
    std::optional<Taken> takes;
};

/// The definition of `in` that has the full name, the kind and the parameters of `def`, which is
/// told from others of its name by those; kNone for none, `but` among them. Not one that is what
/// another of `from` was: of two `void f(int, int)` each stays where it is.
std::uint32_t called_as(const FileFacts& from, std::uint32_t def, const FileFacts& in,
                        std::uint32_t but = kNone) {
    const Alike alike(from, def);
    for (std::uint32_t d = 0; d < in.defs.size(); ++d) {
        if (d == but || !alike(in, d)) {
            continue;
        }
        const auto its = def_at_place(in, d, from);
        if (its == kNone || its == def || !alike(from, its)) {
            return d;
        }
    }
    return kNone;
}

/// C++ declares a function as often as it likes, and an `#if` may have two bodies of it: the one of
/// `in` that comes as `def` does among those that are alike. kNone: they are not as many.
std::uint32_t in_its_turn(const FileFacts& from, std::uint32_t def, const FileFacts& in) {
    const Alike alike(from, def);
    std::size_t before = 0;
    std::size_t all = 0;
    for (std::uint32_t d = 0; d < from.defs.size(); ++d) {
        const bool one = alike(from, d);
        before += one && d < def ? 1U : 0U;
        all += one ? 1U : 0U;
    }
    std::uint32_t found = kNone;
    std::size_t there = 0;
    for (std::uint32_t d = 0; d < in.defs.size(); ++d) {
        if (alike(in, d)) {
            found = there == before ? d : found;
            ++there;
        }
    }
    return there == all ? found : kNone;
}

/// Whether both have as many definitions of the full name and the kind of `def`, one of `from`.
bool as_many(const FileFacts& from, std::uint32_t def, const FileFacts& in) {
    const Identity want = identity(from, def);
    const auto count = [&](const FileFacts& facts) {
        std::size_t out = 0;
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            const Identity each = identity(facts, d);
            out += each.qualified_name == want.qualified_name && each.kind == want.kind ? 1U : 0U;
        }
        return out;
    };
    return count(from) == count(in);
}

} // namespace

bool told_by_what_it_takes(const FileFacts& facts, std::uint32_t def) {
    return taken(facts, def).has_value();
}

std::string what_it_takes(const FileFacts& facts, std::uint32_t def) {
    const auto takes = taken(facts, def);
    if (!takes || !takes->called_with.empty()) {
        return std::string(takes ? takes->called_with : std::string_view{});
    }
    return std::to_string(takes->least) + "-" + std::to_string(takes->most) + " " +
           std::to_string(takes->types);
}

std::uint32_t def_like(const FileFacts& from, std::uint32_t def, const FileFacts& in) {
    const auto placed = placed_as(from, def, in);
    const auto takes = taken(from, def);
    const bool fits = !takes || (placed != kNone && taken(in, placed) == takes);
    if (takes && in.language == "cpp" && (!fits || from.defs.ordinal[def] != 0)) {
        if (const auto same = in_its_turn(from, def, in); same != kNone) {
            return same;
        }
    }
    if (fits) {
        return placed;
    }
    // An overload that was typed above another has the place that this one had.
    if (const auto same = called_as(from, def, in); same != kNone) {
        return same;
    }
    // It has other parameters by now, but where the one at its place is another's. With an overload
    // more or less than there were nobody tells which of them that is.
    const bool another =
        placed != kNone && (called_as(in, placed, from, def) != kNone ||
                            (indexer::overloads(in.language) && !as_many(from, def, in)));
    return another ? kNone : placed;
}

} // namespace ulsp::lsp::detail
