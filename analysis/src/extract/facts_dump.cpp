#include "analysis/extract/facts_dump.hpp"

#include "analysis/extract/own_blocks.hpp"

#include <cstddef>
#include <limits>
#include <string>

namespace ulsp::analysis::extract {
namespace {

constexpr std::size_t kMaxText = 60;

std::string pos(const Range& r) {
    return std::to_string(r.start_line + 1) + ":" + std::to_string(r.start_col + 1) + "-" +
           std::to_string(r.end_line + 1) + ":" + std::to_string(r.end_col + 1);
}

// Whitespace runs collapsed to one space, quoted, capped.
std::string quoted(std::string_view text) {
    std::string out = "\"";
    bool space = false;
    for (const char c : text) {
        if (out.size() > kMaxText) {
            out += "...";
            break;
        }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            space = true;
            continue;
        }
        if (space && out.size() > 1) {
            out += ' ';
        }
        space = false;
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "\"";
}

std::string_view slice(std::string_view source, Span s) {
    return s.empty() || s.end > source.size() ? std::string_view{}
                                              : source.substr(s.begin, s.end - s.begin);
}

} // namespace

std::string dump(const FileFacts& f, std::string_view source) {
    std::string out = "language " + f.language;
    if (f.unparsed) {
        out += " unparsed=" + std::string(to_string(f.skip));
    }
    if (f.partial) {
        out += " partial";
    }
    if (f.syntax_errors) {
        out += " syntax-errors";
    }
    out += '\n';

    const auto& d = f.defs;
    for (std::size_t i = 0; i < d.size(); ++i) {
        std::string indent;
        for (auto p = d.parent[i]; p != kNone; p = d.parent[p]) {
            indent += "  ";
        }
        out += indent + "def " + std::string(to_string(d.kind[i])) + " " +
               std::string(f.str(d.qualified_name[i]));
        if (d.ordinal[i] != 0) {
            out += "#" + std::to_string(d.ordinal[i]);
        }
        out += " @" + pos(d.range[i]) + " name@" + pos(d.name_range[i]);
        if (d.visibility[i] != Visibility::unspecified) {
            out += " vis=" + std::string(to_string(d.visibility[i]));
        }
        if (d.modifiers[i] != 0) {
            out += " mods=";
            bool first = true;
            // Every bit, the ones extraction sets after the keywords' (a bit
            // with no name shows as `bit<N>`, never silently dropped).
            for (int b = 0; b < std::numeric_limits<Modifiers>::digits; ++b) {
                const auto bit = Modifiers{1} << static_cast<unsigned>(b);
                if ((d.modifiers[i] & bit) != 0) {
                    const auto name = modifier_name(bit);
                    out += (first ? "" : ",") +
                           (name.empty() ? "bit" + std::to_string(b) : std::string(name));
                    first = false;
                }
            }
        }
        if (const auto on = f.receiver_of(static_cast<std::uint32_t>(i)); !on.empty()) {
            out += " on=" + std::string(on);
        }
        if (d.type[i].length != 0) {
            out += " type=" + std::string(f.str(d.type[i]));
        }
        out += " sig=" + quoted(slice(source, d.signature[i]));
        if (!d.doc[i].empty()) {
            out += " doc=" + quoted(slice(source, d.doc[i]));
        }
        out += '\n';
    }
    const auto& params = f.params;
    for (std::size_t i = 0; i < params.size(); ++i) {
        out += "param " + std::string(f.str(d.qualified_name[params.owner[i]])) + " " +
               std::string(f.str(params.name[i])) + " @" + std::to_string(params.span[i].begin) +
               "-" + std::to_string(params.span[i].end) +
               ((params.keyword[i] & Params::kByLabel) != 0 ? " keyword" : "") +
               ((params.keyword[i] & Params::kCalledOn) != 0 ? " called-on\n" : "\n");
    }
    for (std::size_t i = 0; i < f.refs.size(); ++i) {
        out += "ref " + std::string(to_string(f.refs.context[i])) + " " +
               std::string(f.str(f.refs.name[i])) + " @" + pos(f.refs.range[i]);
        if (f.refs.enclosing[i] != kNone) {
            out += " in=" + std::string(f.str(d.qualified_name[f.refs.enclosing[i]]));
        }
        if (f.refs.receiver[i].length != 0) {
            out += " recv=" + std::string(f.str(f.refs.receiver[i]));
        }
        if (f.refs.receiver_via[i] != TypeVia::none) {
            const auto via = f.refs.receiver_via[i];
            out += (via == TypeVia::type          ? " rtype="
                    : via == TypeVia::call_result ? " rcall="
                                                  : " rpath=") +
                   std::string(f.str(f.refs.receiver_type[i]));
        }
        if (f.refs.guarded[i] != 0) {
            out += " guarded";
        }
        const auto row = static_cast<std::uint32_t>(i);
        out += heads_own_block(f.refs, row) ? " own_block" : "";
        const auto passed = counts_types(f.language) ? std::nullopt : f.refs.passed(row);
        out += passed ? " passes=" + std::to_string(*passed) : "";
        const bool call = f.refs.context[i] == RefContext::call;
        const auto mixin = call ? Mixin::none : f.refs.mixed(row);
        out += of_singleton_class(mixin) ? " singleton" : "";
        out += mixin == Mixin::prepended || mixin == Mixin::extended_first ? " prepended" : "";
        if (f.refs.context[i] == RefContext::inherit && f.refs.enclosing[i] == kNone &&
            f.refs.receiver_type[i].length != 0) {
            out += " into=" + std::string(f.str(f.refs.receiver_type[i]));
        }
        out += '\n';
    }
    for (std::size_t i = 0; i < f.bindings.size(); ++i) {
        out += "bind " + std::string(f.str(f.bindings.name[i])) + ": " +
               std::string(f.str(f.bindings.type[i]));
        if (f.bindings.scope[i] != kNone) {
            out += " in=" + std::string(f.str(d.qualified_name[f.bindings.scope[i]]));
        }
        out += '\n';
    }
    const auto span = [](Span at) {
        return " @" + std::to_string(at.begin) + "-" +
               (at.end == kNone ? std::string{} : std::to_string(at.end)) + '\n';
    };
    const auto& im = f.imports;
    for (std::size_t i = 0; i < im.size(); ++i) {
        out += std::string(im.reexport[i] != 0       ? "reexport "
                           : im.project_wide[i] != 0 ? "project import "
                                                     : "import ") +
               quoted(f.str(im.spec[i])) + " @" + pos(im.range[i]);
        if (im.bound_count[i] != 0) {
            out += " names=";
            for (std::uint32_t k = 0; k < im.bound_count[i]; ++k) {
                const auto name = f.str(im.bound_names[im.first_bound[i] + k]);
                const auto exported = f.str(im.exported_names[im.first_bound[i] + k]);
                out += (k == 0 ? "" : ",") + std::string(name);
                out += exported.empty() || exported == name ? "" : "=" + std::string(exported);
                const auto seen = im.bound_visible[im.first_bound[i] + k];
                if (seen != im.visible[i]) { // a Python `global` or `nonlocal` name
                    out += seen.empty()
                               ? "@file"
                               : "@" + std::to_string(seen.begin) + "-" + std::to_string(seen.end);
                }
            }
        }
        out += im.visible[i].empty() ? "\n" : " in" + span(im.visible[i]);
    }
    const auto& usings = f.cpp->usings;
    for (std::size_t i = 0; i < usings.size(); ++i) {
        out += (usings.enumerators[i] != 0 ? "using enum " : "using ") +
               std::string(f.str(usings.path[i])) + span(usings.statement[i]);
    }
    const auto& directives = *f.namespace_directives;
    for (std::size_t i = 0; i < directives.size(); ++i) {
        out += (f.language == "kotlin" ? "runs on " : "using namespace ") +
               std::string(f.str(directives.name[i])) +
               span(f.language == "kotlin" ? directives.scope[i] : directives.statement[i]);
    }
    const auto& aliases = *f.namespace_aliases;
    for (std::size_t i = 0; i < aliases.size(); ++i) {
        out += (f.language == "cpp" ? "namespace " : "export ") +
               std::string(f.str(aliases.name[i])) + " = " + std::string(f.str(aliases.target[i])) +
               span(aliases.statement[i]);
    }
    for (std::size_t i = 0; i < f.tests.size(); ++i) {
        out += "test " + std::string(to_string(f.tests.kind[i])) + " " +
               quoted(f.str(f.tests.name[i])) + " @" + pos(f.tests.range[i]);
        if (f.tests.def[i] != kNone) {
            out += " def=" + std::string(f.str(d.qualified_name[f.tests.def[i]]));
        }
        out += '\n';
    }
    for (std::size_t i = 0; i < f.literals.size(); ++i) {
        out += "literal " + std::string(f.str(f.literals.label[i])) + " " +
               quoted(f.str(f.literals.value[i])) + " @" + pos(f.literals.range[i]) + '\n';
    }
    return out;
}

} // namespace ulsp::analysis::extract
