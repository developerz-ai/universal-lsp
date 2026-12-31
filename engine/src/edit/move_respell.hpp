// The edits that give one import its new text: which spelling is taken, and where it is written.
#ifndef ULSP_ENGINE_SRC_EDIT_MOVE_RESPELL_HPP
#define ULSP_ENGINE_SRC_EDIT_MOVE_RESPELL_HPP

#include "edit/include_guards.hpp"
#include "edit/move_leads.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit::detail {

class Respelling {
public:
    /// Both outlive it.
    Respelling(const Layouts& layouts, const Leads& leads) : layouts_(layouts), leads_(leads) {}

    /// Rewrites `stale` in `edits`, an import of any language but Python; else says why it cannot.
    /// `facts` and `guards` are of `text`, the file that is at `importer` now.
    std::string respell(const analysis::extract::FileFacts& facts, const Stale& stale,
                        std::string_view text, std::string_view importer, ImportStyle style,
                        IncludeGuards& guards, std::vector<TextEdit>& edits) const;

private:
    /// How `import` may be written, best first. Of a file that is not `known`, for nobody indexed
    /// it: the same name, from where the importer is then.
    std::vector<std::string> spellings(const StaleImport& import, ImportStyle style,
                                       bool known) const;
    /// The first of them that can stand behind `quote` and leads where `stale` has to. nullopt:
    /// none; `escaped` has a sign that one of them has and would have to escape.
    std::optional<std::string> chosen(const StaleImport& import, const Stale& stale,
                                      ImportStyle style, char quote, std::string& escaped) const;
    /// Rewrites what of `guards` asks for the header that `import` includes; else says why not.
    std::string respell_guards(const StaleImport& import, const Stale& stale, std::string_view text,
                               IncludeGuards& guards, std::vector<TextEdit>& edits) const;
    std::string moved_include_directory(const StaleImport& import) const;
    bool is_included(const StaleImport& import, std::string_view spelling) const;

    const Layouts& layouts_;
    const Leads& leads_;
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_MOVE_RESPELL_HPP
