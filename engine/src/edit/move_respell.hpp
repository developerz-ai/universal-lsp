// The edits that give one import its new text: which spelling is taken, and where it is written.
#ifndef ULSP_ENGINE_SRC_EDIT_MOVE_RESPELL_HPP
#define ULSP_ENGINE_SRC_EDIT_MOVE_RESPELL_HPP

#include "edit/move_leads.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit::detail {

class Respelling {
public:
    /// Both outlive it.
    Respelling(const Layouts& layouts, const Leads& leads) : layouts_(layouts), leads_(leads) {}

    /// Rewrites `stale` in `edits`, an import of any language but Python; else says why it cannot.
    /// `facts` are of `text`, the file that is at `importer` now.
    std::string respell(const analysis::extract::FileFacts& facts, const Stale& stale,
                        std::string_view text, std::string_view importer, ImportStyle style,
                        std::vector<TextEdit>& edits) const;

private:
    std::string moved_include_directory(const StaleImport& import) const;
    bool is_included(const StaleImport& import, std::string_view spelling) const;

    const Layouts& layouts_;
    const Leads& leads_;
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_MOVE_RESPELL_HPP
