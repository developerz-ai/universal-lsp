// The edits of one file as its imports give them, each planned by itself: here is where no two of
// them may meet.
#ifndef ULSP_ENGINE_SRC_EDIT_DISJOINT_EDITS_HPP
#define ULSP_ENGINE_SRC_EDIT_DISJOINT_EDITS_HPP

#include "engine/edit/text_edit.hpp"

#include <cstdint>
#include <iterator>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::edit::detail {

class DisjointEdits {
public:
    /// Adds `edits`, which belong together, or none of them: false when one would write over what
    /// another writes. The same edit twice is one: two imports of a module say one thing of a use.
    bool add(const std::vector<TextEdit>& edits) {
        std::vector<Place> added;
        for (const auto& edit : edits) {
            const Place at{edit.begin, edit.end};
            const auto [there, is_new] = texts_.try_emplace(at, edit.text);
            if (is_new) {
                added.push_back(at);
            }
            if (is_new ? meets_another(there) : there->second != edit.text) {
                for (const auto& each : added) {
                    texts_.erase(each);
                }
                return false;
            }
        }
        return true;
    }

    /// In their order.
    std::vector<TextEdit> all() const {
        std::vector<TextEdit> out;
        out.reserve(texts_.size());
        for (const auto& [at, text] : texts_) {
            out.push_back({at.first, at.second, text});
        }
        return out;
    }

private:
    using Place = std::pair<std::uint32_t, std::uint32_t>;
    using Texts = std::map<Place, std::string>;

    /// Those beside it are enough to ask: no two of the others meet.
    bool meets_another(Texts::const_iterator edit) const {
        const auto next = std::next(edit);
        return (edit != texts_.begin() && std::prev(edit)->first.second > edit->first.first) ||
               (next != texts_.end() && next->first.first < edit->first.second);
    }

    Texts texts_;
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_DISJOINT_EDITS_HPP
