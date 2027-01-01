// What a Python module says of one of its names: worked out once for all of a batch that ask, as a
// file calls the few names that it imports again and again.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_NAME_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_NAME_HPP

#include "analysis/extract/python_arms.hpp"
#include "analysis/extract/python_names.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

struct Outcome;
struct Workspace;

struct PythonName {
    /// extract::TopNames::of() it.
    std::vector<extract::TopBinding> all;
    /// By a definition or a variable of the module.
    bool defined = false;
    /// By a value that no definition stands for (extract::kGivenValue).
    bool given = false;
    /// By an import, a function's own too; `inside`: by such a one.
    bool imported = false;
    bool inside = false;
    /// The module is a package, which has a file that is called so.
    bool of_package = false;
    bool a_file = false;
    /// So many statements bind it that none of them is an answer: nobody goes through them all for
    /// each use.
    bool crowded = false;
    /// Definitions bind it, of one sort, and nothing else does: the file's own lookup says then all
    /// there is to it. Not where it is crowded.
    bool only_defined = false;
    /// The module has another by the name once it is read further.
    bool again = false;
    /// Several statements bind it, and one of them is in an arm of an `if` or a `try`
    /// (extract::PythonArms): code in an arm may have less of it.
    bool in_arms = false;
    /// The ends of those that an annotation finds which stands above another
    /// (extract::kReadBetween).
    std::vector<std::uint32_t> between;
    /// python_rows() of a crowd, by what the use is.
    std::map<extract::RefContext, std::vector<std::uint32_t>> looked_through;
    /// binding_of() it, once somebody asked for that.
    std::optional<Sid> binding;

    /// What the file whose references are resolved found that it is, for code that sees no import
    /// of a function: asked for each reference, and consulted for by then what that takes.
    struct Found {
        std::uint64_t turn = 0;                      // Workspace::turn
        std::optional<bool> told;                    // PythonUses::told_by_name()
        std::optional<std::optional<FileId>> called; // PythonUses::module_called()
        /// PythonUses::type_called(), for code of that definition alone: each asks for few types,
        /// and again for each value of one.
        std::pair<std::uint32_t, std::shared_ptr<const Outcome>> type;
    };

    Found found;
};

/// By file << 32 | name. One stays where it is when another comes.
using PythonNameTable =
    std::unordered_map<std::uint64_t, PythonName, ankerl::unordered_dense::hash<std::uint64_t>>;

/// Of the module `file`. Good until the answers of the batch are cleared.
PythonName& python_name(Workspace& ws, FileId file, Sid name);

/// The definitions of the name in `file` that a use of it may mean, in order. Of more than are
/// looked through those of the module that are too many to be listed are left out, or a file that
/// uses the name as often as it binds it would go through all of them each time.
std::span<const std::uint32_t> python_rows(Workspace& ws, FileId file, Sid name,
                                           extract::RefContext context);

/// The arms at the top of `file`, for the same batch.
const extract::PythonArms& python_arms(Workspace& ws, FileId file);

/// What the lookups ask of the body of a class again and again.
struct PythonClassBody {
    std::vector<std::uint32_t> methods; // in the order of the file
    /// Where its statements begin: what begins further in stands under a condition, or in a method.
    std::uint32_t column = 0;

    /// The last method before `def`, or extract::kNone.
    std::uint32_t method_before(std::uint32_t def) const;
};

/// Of class `cls`, for the same batch.
const PythonClassBody& python_class_body(Workspace& ws, SymRef cls);

/// The interned binding_of() a name of the module `file`.
Sid python_binding(Workspace& ws, FileId file, Sid name);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PYTHON_NAME_HPP
