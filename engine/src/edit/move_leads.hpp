// Where an import leads in each of the two layouts of a move, and which of them need another text.
#ifndef ULSP_ENGINE_SRC_EDIT_MOVE_LEADS_HPP
#define ULSP_ENGINE_SRC_EDIT_MOVE_LEADS_HPP

#include "edit/move_spelling.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit::detail {

/// Where an import leads.
struct Lead {
    std::vector<std::string> files; // sorted
    /// None of them: the path it says all the same, of a file that is not indexed.
    std::string at;
    /// NamedFiles::perhaps: `files` are what it may be.
    bool perhaps = false;

    /// They lead to one place, for certain or not.
    friend bool operator==(const Lead& a, const Lead& b) {
        return a.files == b.files && a.at == b.at;
    }

    bool none() const { return files.empty() && at.empty(); }
};

/// An import that needs another text, and where it led.
struct Stale {
    enum class What : std::uint8_t {
        broken, // by the move: it needs another text, or `why` says that none will do
        ahead,  // it says already where the file goes: no edit, but told
        may_be, // nothing here can place it, and it has the file's name: no edit, but told
    };

    std::uint32_t row = 0;
    Lead was;
    Lead expected;
    std::string why;
    What what = What::broken;
};

/// `./worker` of `./worker?url`: the rest is a bundler's.
std::string_view path_in(std::string_view spec, ImportStyle style);

/// The path that Python's `..app.till` says from `importer`.
std::optional<std::string> python_path(std::string_view importer, std::string_view spec);

/// The path that `text` says from the file it is in, whether anything is there or not.
std::optional<std::string> place_of(const analysis::resolve::ImportText& text, ImportStyle style);

/// What moves, by the names an import may have for it where the resolver finds no file.
class MovedNames {
public:
    MovedNames(const indexer::IndexSnapshot& snap, const std::filesystem::path& root,
               const Layouts& layouts, const MoveRequest& request);

    enum class Fit : std::uint8_t {
        none,
        may,  // one word, which is a package's as often as not
        does, // all of it but an alias is the end of the path of what moves
    };

    /// How the import `text`, which led to `was` alone, fits something that moves; `what` is that.
    Fit fit(const analysis::resolve::ImportText& text, ImportStyle style, const Lead& was,
            std::string& what) const;

private:
    struct Named {
        std::string path; // without an ending
        std::string file; // the file, or a directory that is a package to Python by itself
    };

    void add(std::string_view path, const std::string& file);
    /// What moves and whose path ends with `path`, a whole one or without an ending.
    const Named* ending_in(std::string_view path) const;
    bool known_package(const std::string& name, std::string_view importer) const;
    bool asked_for(const std::string& name, std::string_view importer) const;
    bool installed(const std::string& name, std::string_view directory) const;
    Fit script(std::string_view spec, std::string_view importer, std::string& what) const;
    Fit python(const analysis::resolve::ImportText& text, const Lead& was, std::string& what) const;
    Fit path(const analysis::resolve::ImportText& text, ImportStyle style, std::string& what) const;

    const std::filesystem::path& root_;
    std::multimap<std::string, Named, std::less<>> names_; // by the last part
    /// The texts of the package.json files, each by its directory.
    std::map<std::string, const std::string*, std::less<>> packages_;
    /// The packages that each of those asks for, once somebody wants to know.
    mutable std::map<std::string_view, std::set<std::string>> asked_for_;
    /// Whether a directory, or one above it, has a package in its node_modules: by the two.
    mutable std::map<std::pair<std::string, std::string>, bool> installed_;
};

class Leads {
public:
    /// `links`: those that lead after the move to what they lead to now, and that may be filled in
    /// later.
    Leads(const Layouts& layouts, const std::filesystem::path& root, const MovedNames& names,
          const std::vector<WorkspaceLink>& links)
        : layouts_(layouts), root_(root), names_(names), links_(links) {}

    static analysis::resolve::ImportText text_of(const analysis::extract::FileFacts& facts,
                                                 std::uint32_t row, std::string_view importer,
                                                 std::span<const std::string_view> taken);

    /// `by_path`: the import is of a place, whether anything is known to be there or not.
    static Lead lead(const analysis::resolve::ImportFiles& files,
                     analysis::resolve::ImportText text, ImportStyle style, bool by_path);

    /// Whether `text`, which leads to `is` after the move, leads where it has to: a new file that
    /// an earlier call has put in place, and whose old one is gone, is nowhere in `due`.
    bool same(Lead is, const Lead& due, const analysis::resolve::ImportText& text,
              ImportStyle style) const;

    /// The imports of the file at `importer` that do not lead after the move where they have to.
    std::vector<Stale> stale_in(const analysis::extract::FileFacts& facts,
                                std::string_view importer, ImportStyle style) const;

private:
    std::string now(std::string_view path) const { return path_after(layouts_.moves, path); }

    bool by_path(const analysis::resolve::ImportText& text, ImportStyle style) const;
    /// The file that `text`, of the lead `was`, names as a URL does, `./a%20b.js` or
    /// `./till.js#desk`, and not as a path, if that or what it names as a path moves; empty: none.
    std::string named_as_url(const analysis::resolve::ImportText& text, ImportStyle style,
                             const Lead& was) const;
    Lead expected(const Lead& was) const;
    /// Whether what reads the text finds `is` by it as it found `was`: the resolver forgives more
    /// than a compiler, and has more roots than a program. If not, `why` may have what stands
    /// against any other text too.
    bool reads(const analysis::resolve::ImportText& text, const Lead& was, const Lead& is,
               ImportStyle style, std::string& why) const;
    bool python_reads(const analysis::resolve::ImportText& text, const Lead& was, const Lead& is,
                      std::string& why) const;
    /// The file that moves and that `text` names through a symbolic link; empty: none.
    std::string through_link(const analysis::resolve::ImportText& text, ImportStyle style) const;
    /// A script and the declarations beside it, of which one moves; empty: that is not so.
    std::string parted(const Lead& was) const;

    const Layouts& layouts_;
    const std::filesystem::path& root_;
    const MovedNames& names_;
    const std::vector<WorkspaceLink>& links_;
    mutable std::optional<bool> searches_src_; // asked once, and by few moves
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_MOVE_LEADS_HPP
