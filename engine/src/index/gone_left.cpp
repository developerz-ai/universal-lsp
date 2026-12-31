#include "index/gone_left.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "index/name_subject.hpp"
#include "index/side_by_side.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::kNone;

std::string_view owner_in(const analysis::extract::FileFacts& facts, std::uint32_t def) {
    const auto& defs = facts.defs;
    const auto up = defs.parent[def];
    return up == kNone ? owner_part(facts.str(defs.qualified_name[def]))
                       : last_part(facts.str(defs.name[up]));
}

LeftOfFile::LeftOfFile(const FileFacts& before, const EarlierText& text, const FileFacts* left,
                       const FileFacts* now, std::function<std::optional<FileFacts>()> after)
    : before_(before), text_(text), held_(left != nullptr ? left : now),
      held_is_(left != nullptr ? Fate::stays : Fate::moved), after_(std::move(after)) {
    for (std::uint32_t def = 0; held_ != nullptr && def < held_->defs.size(); ++def) {
        called_[name_in(*held_, def)].push_back(def);
    }
}

std::string_view LeftOfFile::name_in(const FileFacts& facts, std::uint32_t def) const {
    return facts.str(text_.whole ? facts.defs.qualified_name[def] : facts.defs.name[def]);
}

Fate LeftOfFile::of(std::uint32_t def) {
    const auto called = called_.find(name_in(before_, def));
    if (called == called_.end()) {
        if (text_.whole) {
            return Fate::gone;
        }
        return !goes(def) || put_back(def) ? Fate::stays : Fate::gone;
    }
    if (!goes(def)) {
        return held_is_;
    }
    auto standing = called->second;
    if (!text_.whole) {
        if (!placed(def)) {
            return put_back(def) ? held_is_ : Fate::unclear;
        }
        std::erase_if(standing, [&](std::uint32_t other) { return !of_its_owner(def, other); });
    }
    if (standing.empty()) {
        return Fate::gone;
    }
    if (!put_back(def)) {
        return beside(def, standing);
    }
    // `pick(int)` that went from A and came to B is no more in A, whose `pick(String)` stands.
    return back_in_its_owner(def) ? held_is_ : Fate::unclear;
}

/// Where fewer of its name are there than before, `standing` those, with its owner.
Fate LeftOfFile::beside(std::uint32_t def, const std::vector<std::uint32_t>& standing) const {
    auto fate = Fate::gone;
    for (const auto other : standing) {
        const auto side = side_by_side({&before_, def}, {held_, other});
        if (side == SideBySide::hidden) {
            return held_is_; // a declaration of it, or one name for whatever defines it
        }
        fate = side == SideBySide::perhaps ? Fate::unclear : fate;
    }
    return fate;
}

/// By what is around it in its hunk, by its name (`func (t *Till) Open()`), or by where its line
/// begins: at the edge of the file nothing is in a type.
bool LeftOfFile::placed(std::uint32_t def) const {
    const auto& defs = before_.defs;
    if (text_.whole) {
        return true;
    }
    if (!analysis::extract::given_to(before_, def).empty()) {
        return false;
    }
    const auto hunk_of = [&](std::uint32_t of) {
        const auto line = defs.name_range[of].start_line;
        return line < text_.lines.size() ? text_.lines[line].hunk : text_.lines.size();
    };
    if (const auto up = defs.parent[def]; up != kNone) {
        return hunk_of(up) == hunk_of(def); // else a class may have ended between the two
    }
    if (!owner_in(before_, def).empty()) {
        return true;
    }
    const auto begin = defs.name_range[def].bytes.begin;
    const std::string_view before = std::string_view(text_.text).substr(0, begin);
    const auto line = before.rfind('\n') + 1; // npos + 1 is 0
    return text_.text[line] != ' ' && text_.text[line] != '\t';
}

/// Whether `other`, which the file has now, is in what `def` was in. That is known.
bool LeftOfFile::of_its_owner(std::uint32_t def, std::uint32_t other) const {
    const auto owner = owner_in(before_, def);
    return owner.empty() ? !analysis::extract::is_member(*held_, other)
                         : owner_in(*held_, other) == owner;
}

/// Whether the diff takes out the line that names `def`.
bool LeftOfFile::goes(std::uint32_t def) const {
    const auto line = before_.defs.name_range[def].start_line;
    return line < text_.lines.size() && text_.lines[line].goes;
}

/// Whether there are as many definitions of its name after the diff as before: in the file, or, of
/// a few lines, in those.
bool LeftOfFile::put_back(std::uint32_t def) {
    if (!fewer_) {
        fewer_.emplace();
        for (std::uint32_t i = 0; i < before_.defs.size(); ++i) {
            ++(*fewer_)[name_in(before_, i)];
        }
        if (text_.whole) {
            for (const auto& [name, those] : called_) {
                (*fewer_)[name] -= static_cast<std::int64_t>(those.size());
            }
        } else {
            facts_after_ = after_();
            for (std::uint32_t i = 0; facts_after_ && i < facts_after_->defs.size(); ++i) {
                --(*fewer_)[name_in(*facts_after_, i)];
                --fewer_in_[{owner_in(*facts_after_, i), name_in(*facts_after_, i)}];
            }
            for (std::uint32_t i = 0; i < before_.defs.size(); ++i) {
                ++fewer_in_[{owner_in(before_, i), name_in(before_, i)}];
            }
        }
    }
    return fewer_->at(name_in(before_, def)) <= 0;
}

/// The same of those in what `def` was in, once put_back() has counted. Of a few lines alone: one
/// that they show in nothing may be back there.
bool LeftOfFile::back_in_its_owner(std::uint32_t def) const {
    if (text_.whole) {
        return true;
    }
    const auto fewer = [&](std::string_view owner) {
        const auto at = fewer_in_.find({owner, name_in(before_, def)});
        return at == fewer_in_.end() ? 0 : at->second;
    };
    const auto owner = owner_in(before_, def);
    return fewer(owner) + (owner.empty() ? 0 : std::min<std::int64_t>(fewer({}), 0)) <= 0;
}

} // namespace ulsp::indexer
