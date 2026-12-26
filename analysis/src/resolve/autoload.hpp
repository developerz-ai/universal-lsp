// Where an autoloader finds a constant that no file requires: in the file its name spells,
// below a root of the program (Ruby's Zeitwerk). What the roots are, the language's plugin
// says (`autoload`, plugin::AutoloadRules), and the project's own files beside it
// (`@literal.autoload_root`); which program a file is of, where the application is.
//
// A constant and a path are compared with case and `_` left aside: the file itself says how
// its constant is spelled (`HTMLParser` in html_parser.rb), and an autoloader that expects
// another spelling of it refuses the file.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_AUTOLOAD_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_AUTOLOAD_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/types.hpp"
#include "engine/plugin/compile_rules.hpp"
#include "file_set.hpp"

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// `Foo::BarBaz`, `foo/bar_baz` -> `foo/barbaz`.
std::string spelled_alike(std::string_view path_or_constant);

class Autoload {
public:
    explicit Autoload(const FileSet& files) : files_(files) {}

    /// What a file's literals say of autoloading (plugin::literal_kind_names).
    struct Settings {
        std::vector<std::string> roots;     // below the application or part the file is of
        std::vector<std::string> ignored;   // below each of those
        std::vector<std::string> libraries; // as the project names them: `aws-sdk-s3`
        std::vector<std::string> acronyms;  // `HTTP`

        bool empty() const {
            return roots.empty() && ignored.empty() && libraries.empty() && acronyms.empty();
        }

        friend bool operator==(const Settings&, const Settings&) = default;
    };

    static Settings settings_of(const extract::FileFacts& facts);
    /// `@literal.<label>` is one of them.
    static bool sets(std::string_view label) noexcept;

    /// The language's rules, once a file of it is here; nothing is autoloaded before.
    void set_rules(const plugin::AutoloadRules& rules) { rules_ = &rules; }

    bool has_rules() const noexcept { return rules_ != nullptr; }

    /// What replacing a file's settings changes.
    struct Change {
        bool roots = false;                 // where any constant is loaded from, or its capitals
        std::vector<std::string> libraries; // spelled_alike(), of each that is new or gone
    };

    /// Replaces what `file` says.
    Change set(FileId file, Settings settings);

    /// `path` coming or going changes which program files are of, or which directories are roots.
    bool marks(std::string_view path) const;

    /// How sure it is that a constant is loaded from a file.
    enum class Home : std::uint8_t {
        none,
        load_path,  // a `require` would find it there
        autoloaded, // below a root of the program of the file that asks
    };

    /// Whether `file` is the home of `constant` for the code of `asking`.
    Home home(std::string_view constant, FileId file, FileId asking);

    /// How a library that the project asks for, and has no source of, is named after a module.
    enum class Library : std::uint8_t {
        none,
        part,  // `aws-sdk-s3`: it opens an `Aws`, most likely, or has a name of its own
        whole, // `stripe`: it defines a `Stripe`
    };

    /// The same of the first name of `constant`.
    Library library(std::string_view constant);

    /// Whether `file` is a test of a gem, below its `test/` or `spec/`, and `asking` is of another
    /// gem of the workspace: no program loads both, whatever their classes are called.
    bool in_anothers_tests(FileId file, FileId asking);

    /// `HttpRequest` with the project's own capitals: `HTTPRequest`.
    std::string with_acronyms(std::string_view constant) const;

    /// Forgets what the files' paths said, for the next Resolver::resolve() batch.
    void clear_answers();

private:
    /// Where a file is below a root.
    struct Place {
        std::string name; // spelled_alike() of its path below the root
        std::string base; // the application or part the root is of
    };

    /// Of the deepest root around `path`; nullopt: none is, or that says it is not below it.
    std::optional<Place> place(std::string_view path);
    /// The directory of the application around `path`; nullopt: none is.
    const std::optional<std::string>& application(std::string_view directory);
    bool owns_roots(std::string_view directory);
    /// The directory of the gem around `directory`, which its `.gemspec` marks; nullopt: none is.
    const std::optional<std::string>& gem(std::string_view directory);
    /// Some file is `directory` and then `glob`.
    bool has_file(std::string_view directory, std::string_view glob) const;
    bool same_program(std::string_view base, std::string_view asking);
    void read_settings();

    /// A root the project sets, whole, and what below it is none.
    struct SetRoot {
        std::string directory;
        std::string base;
        std::vector<std::string> ignored; // directories, whole
    };

    const FileSet& files_;
    const plugin::AutoloadRules* rules_ = nullptr;
    std::map<FileId, Settings> settings_;

    // For one batch.
    bool settings_read_ = false;
    std::vector<SetRoot> set_roots_;
    /// spelled_alike(), those without their source here alone.
    std::map<std::string, Library, std::less<>> libraries_;
    FlatMap<FileId, std::optional<Place>> places_;
    StringMap<std::optional<std::string>> applications_;
    StringMap<bool> owns_roots_;
    StringMap<std::optional<std::string>> gems_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_AUTOLOAD_HPP
