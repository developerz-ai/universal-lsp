// What the code of a Python file says by its imports: `app.till.open()` below `import app.till`,
// which binds `app` alone.
#ifndef ULSP_ENGINE_SRC_EDIT_PYTHON_USES_HPP
#define ULSP_ENGINE_SRC_EDIT_PYTHON_USES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/local_names.hpp"
#include "edit/move_spelling.hpp"
#include "engine/edit/text_edit.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::edit::detail {

/// Of one file, whose text is read once and when the first import asks.
class PythonUses {
public:
    /// All of it outlives this: `facts` are of `text`, the file that is at `importer` now.
    PythonUses(const Layouts& layouts, const analysis::extract::FileFacts& facts,
               std::string_view text, std::string_view importer)
        : layouts_(layouts), facts_(facts), text_(text), importer_(importer) {}

    /// Writes as `to`, in `edits`, every `spec` that is of the import whose module stands at
    /// `module`. The rest of what the code says of its first name still has to find it: else why
    /// it cannot be done.
    std::string rename(std::uint32_t module, std::string_view spec, std::string_view to,
                       std::vector<TextEdit>& edits);

private:
    /// `import app.lamp`, which gives `app` to the variable.
    struct Loaded {
        std::string_view spec;
        std::uint32_t variable = analysis::parse::LocalNames::kNoVariable;
        bool stays = true; // after the move it gives `app` too
    };

    /// A place that says the first name, and the modules of Loaded that it goes on to say, with the
    /// place where each ends: `app` and `app.till` for `app.till.open`.
    struct Said {
        std::uint32_t at = 0;
        std::uint32_t variable = 0;
        bool write = false;
        std::vector<std::pair<std::string_view, std::size_t>> modules;
    };

    struct Package {
        std::vector<Loaded> loaded;
        std::vector<Said> said;
    };

    void read();
    bool still_gives_its_first(std::string_view spec) const;
    std::vector<std::pair<std::string_view, std::size_t>> modules_at(std::size_t at,
                                                                     std::string_view first) const;
    /// Whether code that sees `variable` would find what `outer` holds, were that one not there.
    bool is_behind(std::uint32_t outer, std::uint32_t variable) const;

    const Layouts& layouts_;
    const analysis::extract::FileFacts& facts_;
    std::string_view text_;
    std::string_view importer_;
    bool is_read_ = false;
    std::optional<analysis::parse::LocalNames> names_;          // nullopt: not told apart
    std::map<std::string_view, Package, std::less<>> packages_; // by the first name
    std::vector<std::string_view> specs_;                       // of all Loaded, sorted
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_PYTHON_USES_HPP
