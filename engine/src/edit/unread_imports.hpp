// What a file that no index has read may import, asked of its text before it is parsed: a bundle
// is megabytes, and a move is seconds.
#ifndef ULSP_ENGINE_SRC_EDIT_UNREAD_IMPORTS_HPP
#define ULSP_ENGINE_SRC_EDIT_UNREAD_IMPORTS_HPP

#include "edit/move_leads.hpp"

#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit::detail {

class UnreadImports {
public:
    /// `layouts` outlives it.
    UnreadImports(const indexer::IndexSnapshot& snap, const Layouts& layouts);

    /// Whether the file of `language` at `path`, of whose `facts` nobody read any, may import what
    /// moves: by that name, by one that a tsconfig or a package.json gives it, from its own
    /// directory (`./index`), or, where its directory moves, by a path from there. Or something
    /// else now, and what moves then.
    bool may_be_in(std::string_view language, const analysis::extract::FileFacts& facts,
                   std::string_view path, std::string_view text) const;

private:
    bool leads_there(const analysis::extract::FileFacts& facts, std::string_view path,
                     std::string_view spec) const;

    const Layouts& layouts_;
    std::vector<std::string> names_;     // of each path that moves
    std::vector<std::string> new_names_; // of the same, once it has
    bool directory_ = false;             // one of them is a directory
    /// The first word of what each file of a directory that moves is called by an import.
    std::set<std::string, std::less<>> words_;
    /// The same of every file that moves, by its own name: `index` for `src/index.h`.
    std::set<std::string, std::less<>> paths_;
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_UNREAD_IMPORTS_HPP
