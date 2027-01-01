#ifndef ULSP_TESTS_ANALYSIS_SAVE_REPLAY_HPP
#define ULSP_TESTS_ANALYSIS_SAVE_REPLAY_HPP

#include "analysis/extract/file_facts.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::test {

struct HeadEdit {
    std::string path;
    std::size_t byte;
    std::string from;
    std::string to;
    bool operator==(const HeadEdit&) const = default;
};

using SaveReplay = std::vector<std::vector<HeadEdit>>;

/// Byte offsets are relative to the text immediately before this edit, not the initial text.
inline bool apply_head_edit(std::string& text, const HeadEdit& edit) {
    if (edit.byte > text.size() || edit.from.size() > text.size() - edit.byte ||
        text.compare(edit.byte, edit.from.size(), edit.from) != 0 || edit.from == edit.to) {
        return false;
    }
    text.replace(edit.byte, edit.from.size(), edit.to);
    return true;
}

/// Each function of a TypeScript file `path` by another name.
inline std::vector<HeadEdit> head_edits(const extract::FileFacts& facts, const std::string& path,
                                        std::string_view text) {
    std::vector<HeadEdit> out;
    for (std::uint32_t d = 0; facts.language == "typescript" && d < facts.defs.size(); ++d) {
        const auto name = facts.str(facts.defs.name[d]);
        const auto bytes = facts.defs.name_range[d].bytes;
        if (facts.defs.kind[d] == extract::DefKind::function && !name.empty() &&
            std::ranges::all_of(name, [](char c) { return c >= 'a' && c <= 'z'; }) &&
            text.substr(bytes.begin, bytes.end - bytes.begin) == name) {
            out.push_back({path, bytes.begin, std::string(name), std::string(name) + "z"});
        }
    }
    return out;
}

inline std::string describe_replay(const SaveReplay& replay) {
    std::ostringstream out;
    for (const auto& save : replay) {
        out << "save:\n";
        for (const auto& edit : save) {
            out << std::quoted(edit.path) << ':' << edit.byte << ' ' << std::quoted(edit.from)
                << " -> " << std::quoted(edit.to) << '\n';
        }
    }
    return out.str();
}

/// Given a reproducing sequence, return a deletion-minimal replay, not a globally shortest one.
/// The remaining edits keep their order and original batch boundaries.
template <typename Reproduces>
SaveReplay minimize_saves(SaveReplay saves, Reproduces reproduces) {
    for (bool smaller = true; smaller;) {
        smaller = false;
        for (std::size_t i = 0; i < saves.size() && !smaller; ++i) {
            auto trial = saves;
            trial.erase(trial.begin() + static_cast<std::ptrdiff_t>(i));
            if (reproduces(trial)) {
                saves = std::move(trial);
                smaller = true;
                break;
            }
            for (std::size_t j = 0; j < saves[i].size(); ++j) {
                trial = saves;
                auto& batch = trial[i];
                batch.erase(batch.begin() + static_cast<std::ptrdiff_t>(j));
                if (!batch.empty() && reproduces(trial)) {
                    saves = std::move(trial);
                    smaller = true;
                    break;
                }
            }
        }
    }
    return saves;
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_SAVE_REPLAY_HPP
