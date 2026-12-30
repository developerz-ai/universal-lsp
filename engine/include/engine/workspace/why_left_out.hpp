// Why one path is not in the index, for an answer about it: a question that names a file has none
// where that file is not read, and what follows from it is the rule that leaves it out.
#ifndef ULSP_ENGINE_WORKSPACE_WHY_LEFT_OUT_HPP
#define ULSP_ENGINE_WORKSPACE_WHY_LEFT_OUT_HPP

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace ulsp::workspace {

/// Whether a language plugin reads a file of this name and text.
using ReadsText = std::function<bool(std::string_view path, std::string_view text)>;

/// "there is no such file", "git ignores `secrets/` (.gitignore)", "no language plugin reads it":
/// what follows on `<path> is not indexed: `. No text of the file is ever in it. Of `path`,
/// workspace-relative as the index spells one and not in it, by the rules as they are on the disk
/// now, and Config::decide as the walk has it. Never throws for what is wrong with them: that is
/// the answer then.
std::string why_left_out(const std::filesystem::path& root, const std::string& path,
                         const ReadsText& reads);

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_WHY_LEFT_OUT_HPP
