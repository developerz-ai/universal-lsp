// What a locals query says of one file, sorted by what it means, before any of
// it is resolved: the input of LocalsIndex and LocalNames. The captures are
// those of "`locals` captures" in docs/plugins/authoring.md.
#ifndef ULSP_ANALYSIS_SRC_PARSE_LOCAL_CAPTURES_HPP
#define ULSP_ANALYSIS_SRC_PARSE_LOCAL_CAPTURES_HPP

#include "analysis/parse/locals.hpp"
#include "analysis/parse/pattern_fields.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

struct LocalCaptures {
    struct Region {
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
    };

    /// `@local.after`: what is bound in the region is seen from `from` on.
    struct After {
        Region region;
        std::uint32_t from = 0;
        bool fresh = false;
    };

    /// `@local.leak`: past `from`, the names of the scope `region` are the scope around's too.
    struct Leak {
        Region region;
        std::uint32_t from = 0;
    };

    struct Name {
        std::string_view name;
        std::uint32_t position = 0;
        bool file = false; // `@local.file`, else `@local.outer`
    };

    /// What `#set!` says of a captured name; the captures of one place are merged.
    struct Traits {
        bool member = false;     // `local.member`
        bool labelled = false;   // `local.labelled`
        bool from_outer = false; // `local.from_outer`
        std::string_view rename; // `local.rename`; empty: the new name alone
    };

    struct Use {
        std::string_view name;
        std::uint32_t position = 0;
        bool write = false;
        bool definition = false;
        Traits traits{};
    };

    std::vector<LocalsIndex::Scope> scopes;           // as captured; not nested yet
    std::vector<LocalsIndex::Definition> definitions; // by position, one for each
    std::vector<After> afters;                        // by region
    std::vector<Region> hoisted;                      // by region
    std::vector<Region> outsides;
    std::vector<Leak> leaks;
    std::vector<Name> links;
    /// Uses and definitions, by position, one for each. Nothing a `@local.member` or an
    /// `@local.unsure` names.
    std::vector<Use> uses;
    std::vector<Use> labels; // `@local.label`, by position
    std::vector<Use> unsure; // `@local.unsure`, by position
    /// Type parameters, which are no variables: `T` may be a value beside them. Only with `uses`.
    std::vector<LocalsIndex::Scope> type_scopes;     // `@local.type.scope`
    std::vector<LocalsIndex::Definition> type_names; // `@local.type`, by position
    std::vector<Use> type_uses;                      // those, and `@local.type.reference`
    PatternFields fields;                            // `@local.field` and what is about it
};

/// Throws ConfigError, naming the capture and `what` ("lua locals query"), for a
/// `@local.` capture that means nothing here: read as another, or as none, it would
/// give names wrong scopes and say so nowhere.
void check_locals_captures(const CompiledQuery& query, std::string_view what);

/// The captures that only an editor asks for: extraction runs none of their patterns.
std::span<const std::string_view> editor_captures();

enum class LocalUses : bool {
    left_out, // `uses`, `labels` and `unsure` stay empty: a LocalsIndex reads none
    collected,
};

LocalCaptures collect_locals(const CompiledQuery& query, TSNode root, std::string_view source,
                             const RunOptions& options, LocalUses uses, RunResult& result);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_SRC_PARSE_LOCAL_CAPTURES_HPP
