// A repository and its linked worktrees laid out as git does it, without git: what the
// engine reads of them is HEAD, the refs, `commondir`, `gitdir` and each `.git` file.
#ifndef ULSP_TESTS_ENGINE_WORKSPACE_GIT_REPOSITORY_HPP
#define ULSP_TESTS_ENGINE_WORKSPACE_GIT_REPOSITORY_HPP

#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

namespace ulsp::test {

class GitRepository {
public:
    /// `git_dir`: "project.git" for a bare repository, "<main>/.git" for one with a main
    /// work tree, whose branch `main` is at `commit`.
    explicit GitRepository(std::filesystem::path git_dir, const std::string& commit = {})
        : git_dir_(std::move(git_dir)) {
        write(git_dir_ / "HEAD", "ref: refs/heads/main\n");
        write(git_dir_ / "config", "[core]\n\trepositoryformatversion = 0\n");
        if (!commit.empty()) {
            write(git_dir_ / "refs/heads/main", commit + "\n");
        }
    }

    /// `git worktree add <root>`, its branch (named as the directory) at `commit`.
    void worktree(const std::filesystem::path& root, const std::string& commit) const {
        const std::string name = root.filename().string();
        const std::filesystem::path admin = git_dir_ / "worktrees" / name;
        write(admin / "HEAD", "ref: refs/heads/" + name + "\n");
        write(admin / "commondir", "../..\n");
        write(admin / "gitdir", (root / ".git").string() + "\n");
        write(git_dir_ / "refs/heads" / name, commit + "\n");
        write(root / ".git", "gitdir: " + admin.string() + "\n");
    }

    const std::filesystem::path& git_dir() const noexcept { return git_dir_; }

    static void write(const std::filesystem::path& file, const std::string& text) {
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
    }

private:
    std::filesystem::path git_dir_;
};

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_WORKSPACE_GIT_REPOSITORY_HPP
