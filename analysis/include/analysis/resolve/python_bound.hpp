// What a Python module has by a name: what the statements give that can be the last to bind it
// (extract::TopBinding), each followed into the module that it takes the name from. The one rule
// for everybody who asks, the resolver, the index and the editor alike: one thing, and nothing that
// no file here says, is what the name means; of anything else it is a guess. It is held to what
// Python itself does by `bin/qa python-names`.
#ifndef ULSP_ANALYSIS_RESOLVE_PYTHON_BOUND_HPP
#define ULSP_ANALYSIS_RESOLVE_PYTHON_BOUND_HPP

#include "analysis/extract/python_arms.hpp"
#include "analysis/extract/python_names.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

/// The modules of who asks: which file is where, and what one binds.
class PythonModules {
public:
    /// The modules that a statement may name: one for each root of sys.path that it may be found at
    /// (PythonLead), and whether it may be a library's as well.
    struct Called {
        std::vector<FileId> modules;
        bool outside = false; // or, with none of them, nothing here says where it is

        bool operator==(const Called&) const = default;
    };

    /// What was asked of the files already. Good until one of them changes, comes or goes.
    struct Known {
        std::map<FileId, extract::TopNames> names;
        // By file << 32 | import.
        FlatMap<std::uint64_t, Called> named;
        FlatMap<std::uint64_t, std::vector<FileId>> run;

        /// The modules that import each other, however far around, have one number; `circles`: by
        /// that number.
        FlatMap<FileId, std::uint32_t> circle;
        std::vector<std::vector<FileId>> circles;
        /// What the imports of a module that run with it run of its circle, but for itself.
        FlatMap<FileId, std::vector<FileId>> beside;
        /// What an import may run of the circle of the file it stands in, but for that file.
        std::map<std::uint64_t, FlatSet<FileId>> within;
        std::map<FileId, extract::PythonArms> arms;
        /// By module << 32 | reader: the places of halts().
        FlatMap<std::uint64_t, std::vector<std::uint32_t>> halts;

        void clear() { *this = {}; }
    };

    /// With a Known of its own, or one that others of these share.
    PythonModules() : own_(std::make_unique<Known>()), known_(*own_) {}

    explicit PythonModules(Known& known) : known_(known) {}

    PythonModules(const PythonModules&) = delete;
    PythonModules& operator=(const PythonModules&) = delete;
    PythonModules(PythonModules&&) = delete;
    PythonModules& operator=(PythonModules&&) = delete;
    virtual ~PythonModules() = default;

    /// Null: nobody here says what `file` binds.
    virtual const extract::FileFacts* facts(FileId file) = 0;
    virtual std::string_view path(FileId file) = 0;
    virtual std::optional<FileId> at(std::string_view path) = 0;

    /// extract::TopNames::of() and lists() of a file that has facts. Here and not in a source: that
    /// one would have the class's table, and a test that links the library's objects beside the
    /// library two of them.
    virtual std::vector<extract::TopBinding> bindings(FileId file, std::string_view name) {
        const auto* names = names_of(file);
        return names == nullptr ? std::vector<extract::TopBinding>{} : names->of(name);
    }

    virtual extract::Listed lists(FileId file, std::string_view name) {
        const auto* names = names_of(file);
        return names == nullptr ? extract::Listed::nothing : names->lists(name);
    }

    /// Module `spec`, as `file` calls it: none where it is not here.
    Called lead(FileId file, std::string_view spec);
    /// The module that import `row` of `file` names; what it takes of a package may be a file as
    /// well, and is none of these.
    Called lead(FileId file, std::uint32_t row);

    /// The files of them alone.
    std::vector<FileId> called(FileId file, std::string_view spec) {
        return lead(file, spec).modules;
    }

    std::vector<FileId> named(FileId file, std::uint32_t row) { return lead(file, row).modules; }

    /// `file` is the `__init__.py` of a package.
    bool is_package(FileId file);
    /// The file of the package whose `__init__.py` is `file` that is called `name`.
    std::vector<FileId> beside(FileId file, std::string_view name);
    /// The imports of `file` that are an `import *` with no `__all__` of its own below them.
    std::vector<std::uint32_t> stars_below_list(FileId file);
    /// The package `file` gives itself `name` by a statement that ends by `above`, or, for kNone,
    /// above its first import, from which on others may ask it: who takes the name from it gets
    /// that, and runs no file that is called so.
    bool has_itself(FileId file, std::string_view name, std::uint32_t above);
    /// The files of the package `file` that nobody runs who takes them from it by has_itself().
    std::vector<FileId> hidden(FileId file);
    /// The files that import `row` of `file` runs, had none run before: the packages on the way,
    /// the module, and what it takes of a package that is a file.
    std::vector<FileId> run_by(FileId file, std::uint32_t row);
    /// The files that reading `file` runs by an import of its own, and the packages it is in, which
    /// run before it.
    std::vector<FileId> run_with(FileId file);
    /// The modules that import each other and `file`, itself among them.
    const std::vector<FileId>& circle_of(FileId file);
    /// Those of bindings() that have run for code at `at` of the file, kNone: all. Who asks at a
    /// place reads what stands above the last of them, and that is news to nobody else: this is the
    /// one way to it.
    std::vector<extract::TopBinding> bindings_at(FileId file, std::string_view name,
                                                 std::uint32_t at);
    /// The arms at the top of `file`, for who asks what it has by `name` in one.
    const extract::PythonArms& arms(FileId file, std::string_view name);
    /// Two modules may import each other. The first to be read is then taken from before it is read
    /// to its end: the places of `module` where `reader`, which imports it, may do so for `name`,
    /// each the import that led there.
    std::vector<std::uint32_t> halts(FileId module, FileId reader, std::string_view name);

protected:
    /// What an answer depends on, beside the names that were asked for and where the imports lead
    /// that were followed (PythonBound::open). It is another once
    enum class On : std::uint8_t {
        runs,   // reading `file`, or one in a circle with it, runs one file less
        circle, // something new runs in a circle with `file` in it
        order,  // the statements of `file` bind `name` otherwise, or in another order
    };

    /// Said each time anew, whatever is Known.
    virtual void depends(On what, FileId file, std::string_view name) {
        static_cast<void>(what);
        static_cast<void>(file);
        static_cast<void>(name);
    }

private:
    std::uint32_t circle(FileId file);
    const std::vector<FileId>& run_beside(FileId file);
    const FlatSet<FileId>& within(FileId file, std::uint32_t row);
    const extract::TopNames* names_of(FileId file);

    std::unique_ptr<Known> own_;
    Known& known_;
};

/// More than one statement of `all`, the bindings of a name, gives it, and different things.
bool differs(const std::vector<extract::TopBinding>& all);

struct PythonBound {
    std::vector<SymRef> defs;    // by file and row
    std::vector<FileId> modules; // `from . import coins`: the name is the file
    /// Those of them that the name is only where something runs the file of a package before the
    /// package gives the name to what else it has by it.
    std::vector<FileId> perhaps;
    /// What the definitions are: those of one name in one file are one thing, and which of them is
    /// not told here.
    std::uint32_t things = 0;
    std::uint32_t folders = 0; // `import shop.tills` of a `shop` with no `__init__.py`
    bool unseen = false;       // it may be what a module that is not here has
    /// It may be a value that no definition stands for, or what a module here has by no statement
    /// (`globals()[name] = make()`); `given`: a value of the module whose names python_bound() is
    /// asked for, and of no other.
    bool valued = false;
    bool given = false;
    bool sure = false; // some statement binds it, whatever else runs
    /// The imports (file, row) that another file may lead elsewhere when it comes or goes.
    std::vector<std::pair<FileId, std::uint32_t>> open;

    /// It may be what no definition and no file here is.
    bool other() const { return unseen || given || valued; }

    /// It is the one thing that it names.
    bool one() const { return things + folders + modules.size() == 1 && !other(); }

    /// The same of what is called, or stands for a type: a module cannot be.
    bool one_definition() const { return things == 1 && !other(); }

    /// No statement gives it anything.
    bool nothing() const { return things + folders + modules.size() == 0 && !other(); }
};

/// What `files`, the ones of a module, have by `name`. `at`: for code that runs at that place of
/// it (extract::runs_at), which finds what stands above. `from`: for code that stands there, in an
/// arm of an `if` or not, whenever it runs.
PythonBound python_bound(PythonModules& modules, std::span<const FileId> files,
                         std::string_view name, std::uint32_t at = extract::kNone,
                         std::uint32_t from = extract::kNone);

/// What import `row` of `file` takes by `item`, as its module calls it; "": the module itself.
PythonBound python_taken(PythonModules& modules, FileId file, std::uint32_t row,
                         std::string_view item);

/// What `name` of `module` is for code of `file` that runs at `at`: `module.name`, or as an import
/// there takes it. Of two modules that import each other one may be read to its half only by then.
PythonBound python_read(PythonModules& modules, FileId file, FileId module, std::string_view name,
                        std::uint32_t at);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_PYTHON_BOUND_HPP
