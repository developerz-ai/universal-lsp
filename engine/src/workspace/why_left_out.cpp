#include "engine/workspace/why_left_out.hpp"

#include "engine/core/error.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/workspace/config.hpp"
#include "engine/workspace/defaults.hpp"
#include "engine/workspace/git_index.hpp"
#include "engine/workspace/left_out.hpp"
#include "engine/workspace/workspace.hpp"
#include "workspace/git_rules.hpp"
#include "workspace/read_text.hpp"
#include "workspace/stored_names.hpp"

#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace ulsp::workspace {
namespace {

using detail::EntryKind;

/// `a/`, `a/b/` and `a/b/c.py` of `a/b/c.py`; a directory has its '/' then.
std::vector<std::string> steps(const std::string& path) {
    std::vector<std::string> out;
    for (auto slash = path.find('/'); slash != std::string::npos;
         slash = path.find('/', slash + 1)) {
        out.push_back(path.substr(0, slash + 1));
    }
    out.push_back(path);
    return out;
}

class Reason {
public:
    Reason(const std::filesystem::path& root, const std::string& path)
        : root_(root), path_(path), git_(find_git_layout(root)),
          prefix_(detail::prefix_for(root, git_)), config_(Config::load(root, prefix_)),
          layer_(detail::layers_above(tree_, git_, GitEnv::from_environment(), prefix_)) {
        try {
            tracked_ = git_ ? read_git_index(*git_) : TrackedFiles{};
        } catch (const core::Error&) { // names alone decide then, as for the walk
            tracked_ = {};
        }
    }

    /// The rule that leaves `step` of the path out; "" for none.
    std::string rule(const std::string& step, bool is_dir) {
        enter(step);
        const std::string at = prefix_ + bare(step);
        const Decision decision = config_.decide(layer_, tracked_, at, is_dir);
        const bool ignored = decision.verdict == Verdict::take_tracked &&
                             !tracked_.contains(prefix_ + path_) &&
                             tracked_.under(prefix_ + path_).empty();
        if (!ignored &&
            (decision.verdict == Verdict::take || decision.verdict == Verdict::take_tracked)) {
            return {};
        }
        const std::string what = bare(step) == path_ ? "it" : quoted(step);
        switch (decision.by) {
        case DecidedBy::config:
            return "ulsp.toml excludes " + what + " ([index] exclude)";
        case DecidedBy::never_source:
            return what + " is never source, but some tool's own";
        case DecidedBy::attributes: {
            const LeftOutRule left = config_.left_out_rule(at, is_dir);
            return ".gitattributes leaves " + what + " out by " + quoted(left.attribute) +
                   back(left);
        }
        case DecidedBy::name:
            return what + " is left out by its name" + back(config_.left_out_rule(at, is_dir));
        case DecidedBy::git:
        case DecidedBy::nothing:
            break;
        }
        return "git ignores " + what + ignored_in(at, is_dir);
    }

    bool wanted() const { return config_.wants_file(prefix_ + path_); }

private:
    static std::string quoted(std::string_view text) {
        return "`" + core::one_line(std::string(text)) + "`";
    }

    static std::string bare(std::string_view step) {
        return std::string(step.substr(0, step.size() - (step.ends_with('/') ? 1 : 0)));
    }

    static std::string back(const LeftOutRule& rule) {
        LeftOut row;
        row.bring_back = rule.bring_back;
        return ": `" + core::one_line(toml_line(row)) +
               "` under [index] in ulsp.toml brings it back";
    }

    /// Takes in the `.gitignore` of the directory that `step` is in.
    void enter(const std::string& step) {
        const std::string at = bare(step);
        const auto slash = at.rfind('/');
        const std::string dir = slash == std::string::npos ? "" : at.substr(0, slash + 1);
        const std::string file = dir + ".gitignore";
        if (const auto text = read_git_rules(root_, core::path_from_utf8(file))) {
            layer_ = tree_.adopt(std::make_unique<IgnoreLayer>(
                IgnoreLayer{layer_, IgnoreRules::parse(*text, prefix_ + dir)}));
            files_.emplace(layer_, file);
        }
    }

    /// ` (app/.gitignore)`; "" where it is a rule of git's own configuration.
    std::string ignored_in(const std::string& path, bool is_dir) const {
        for (const IgnoreLayer* layer = layer_; layer != nullptr; layer = layer->parent) {
            if (layer->rules.match(path, is_dir)) {
                const auto file = files_.find(layer);
                return file == files_.end() ? "" : " (" + core::one_line(file->second) + ")";
            }
        }
        return "";
    }

    const std::filesystem::path& root_;
    const std::string& path_;
    std::optional<GitLayout> git_;
    std::string prefix_;
    Config config_;
    TrackedFiles tracked_;
    IgnoreTree tree_;
    const IgnoreLayer* layer_;
    std::map<const IgnoreLayer*, std::string> files_; // where the rules of each stand
};

/// What is said of a file that no rule leaves out, by what it is.
std::string of_itself(const std::filesystem::path& root, const std::string& path,
                      const FileStat& stat, const ReadsText& reads) {
    if (stat.size > max_index_bytes) {
        return skip_reason({.stat = stat, .kind = SkipKind::too_large});
    }
    const auto file = core::MappedFile::open_beneath(root, core::path_from_utf8(path));
    if (!file) {
        return "it cannot be read: " + core::one_line(file.error().problem());
    }
    if (looks_binary(file.value().view())) {
        return "it is " + skip_reason({.stat = stat, .kind = SkipKind::binary});
    }
    return reads(path, file.value().view()) ? "it is new, and not read yet"
                                            : "no language plugin reads it";
}

std::string asked(const std::filesystem::path& root, const std::string& path,
                  const ReadsText& reads) {
    detail::StoredNames names;
    std::vector<std::pair<std::string, detail::PathInfo>> found;
    for (const std::string& step : steps(path)) {
        const bool last = step == path;
        const std::string at = last ? step : step.substr(0, step.size() - 1);
        const auto info = names.stat(root, at);
        if (!info) {
            return "it cannot be read: " + core::one_line(info.error().problem());
        }
        const auto& there = info.value();
        if (there && there->kind == EntryKind::symlink) {
            return (last ? "it" : "`" + core::one_line(step) + "`") +
                   " is a symbolic link, which is not followed";
        }
        if (!there || (!last && there->kind != EntryKind::directory)) {
            return "there is no such file";
        }
        found.emplace_back(step, *there);
    }
    Reason reason(root, path);
    for (const auto& [step, info] : found) {
        if (auto rule = reason.rule(step, info.kind == EntryKind::directory); !rule.empty()) {
            return rule;
        }
    }
    const auto& itself = found.back().second;
    if (itself.kind == EntryKind::directory) {
        return "it is a directory in which no file is indexed";
    }
    if (itself.kind != EntryKind::file) {
        return "it is no regular file";
    }
    if (!reason.wanted()) {
        return "ulsp.toml takes others alone ([index] include, extensions)";
    }
    return of_itself(root, path, itself.stat, reads);
}

} // namespace

std::string why_left_out(const std::filesystem::path& root, const std::string& path,
                         const ReadsText& reads) {
    try {
        return asked(root, path, reads);
    } catch (const core::Error& e) { // a broken ulsp.toml, a `.git` that leads nowhere
        return "what leaves it out cannot be told: " + core::one_line(e.problem());
    }
}

} // namespace ulsp::workspace
