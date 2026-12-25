// What an edit of a file does to the definitions it is not about: the one check every write
// tool passes (mcp/tools/write_plan.hpp), whatever it edits and however it planned it.
//
// The file is read before the edit and after it. Each definition the edit is not about must
// still be there: where the edit moved its name to, in the same definition, of the same kind,
// under the same attributes, decorators and doc comment. The tree is asked, not the plan: a
// deleted line that held a second function, an attribute that now stands above another
// one, a comment nobody closed all read as what they are.
#ifndef ULSP_ENGINE_EDIT_DEFINITION_GUARD_HPP
#define ULSP_ENGINE_EDIT_DEFINITION_GUARD_HPP

#include "analysis/extract/def_extents.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/edit/text_edit.hpp"

#include <cstddef>
#include <cstdint>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit {

/// The definitions of a text, and what belongs to each.
struct Definitions {
    std::string_view text; // which must outlive this
    analysis::extract::FileFacts facts;
    analysis::extract::DefExtents extents;
    std::size_t syntax_errors = 0; // syntax_error_count, and one for each broken guest
};

/// `row`: of FileFacts::defs, whose extent to read too (DefExtents::target).
/// Throws Cancelled when `stop` is requested.
Definitions read_definitions(const analysis::parse::LanguageRegistry& languages,
                             const analysis::parse::Language& language, std::string_view text,
                             std::uint32_t row = analysis::extract::kNone,
                             const std::stop_token& stop = {});

/// What an edit is about, which it may change.
struct Aim {
    /// Its row in the file before the edit; kNone: no definition is to change but by its name.
    std::uint32_t row = analysis::extract::kNone;
    /// A text put beside `row`, not in its place: `row` may get an attribute, and loses nothing.
    bool beside = false;
};

struct Harm {
    std::uint32_t row = 0; // in the file before the edit
    /// Empty: it is gone. Else what it would lose or get.
    std::string change;
};

/// What `edits` of `before`, which make it `after`, do to the definitions they are not about.
std::vector<Harm> harm(const Definitions& before, const std::vector<TextEdit>& edits,
                       const Definitions& after, Aim aim);

/// The definitions besides `row` that share its lines and are not inside it, for a refusal.
std::vector<std::uint32_t> beside(const Definitions& before, std::uint32_t row);

} // namespace ulsp::edit

#endif // ULSP_ENGINE_EDIT_DEFINITION_GUARD_HPP
