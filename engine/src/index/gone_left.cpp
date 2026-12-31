#include "index/gone_left.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "index/name_subject.hpp"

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
        if (text_.whole) {
            whole_names_.insert(held_->str(held_->defs.qualified_name[def]));
        } else {
            called_[held_->str(held_->defs.name[def])].push_back(def);
        }
    }
}

Fate LeftOfFile::of(std::uint32_t def) {
    if (text_.whole) {
        return whole_names_.contains(before_.str(before_.defs.qualified_name[def])) ? held_is_
                                                                                    : Fate::gone;
    }
    const bool called = called_.contains(before_.str(before_.defs.name[def]));
    if (!goes(def)) {
        return called ? held_is_ : Fate::stays;
    }
    if (!called) {
        return put_back(def) ? Fate::stays : Fate::gone;
    }
    if (placed(def)) {
        return stands(def) ? held_is_ : Fate::gone;
    }
    return put_back(def) ? held_is_ : Fate::unclear;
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

/// Whether the file has a definition of the name and the owner of `def`, which are both known.
bool LeftOfFile::stands(std::uint32_t def) const {
    const auto owner = owner_in(before_, def);
    const auto& those = called_.at(before_.str(before_.defs.name[def]));
    return std::ranges::any_of(those, [&](std::uint32_t other) {
        return owner.empty() ? !analysis::extract::is_member(*held_, other)
                             : owner_in(*held_, other) == owner;
    });
}

/// Whether the diff takes out the line that names `def`.
bool LeftOfFile::goes(std::uint32_t def) const {
    const auto line = before_.defs.name_range[def].start_line;
    return line < text_.lines.size() && text_.lines[line].goes;
}

/// Whether the diff has as many definitions of its name after it as before.
bool LeftOfFile::put_back(std::uint32_t def) {
    if (!fewer_) {
        fewer_.emplace();
        for (const auto& name : before_.defs.name) {
            ++(*fewer_)[before_.str(name)];
        }
        facts_after_ = after_();
        for (std::uint32_t i = 0; facts_after_ && i < facts_after_->defs.size(); ++i) {
            --(*fewer_)[facts_after_->str(facts_after_->defs.name[i])];
        }
    }
    return fewer_->at(before_.str(before_.defs.name[def])) <= 0;
}

} // namespace ulsp::indexer
