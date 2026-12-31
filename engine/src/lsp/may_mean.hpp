// Whether a name that nothing explains may be a symbol's, by how it stands in a text, by what that
// imports and by what its language lets a file see. The index asks the same of a file that is saved
// (index/name_members.cpp, index/name_places.cpp); this is for a text that it has not, and for a
// symbol that only a text has. What is not proven to be another's may be this one's.
#ifndef ULSP_ENGINE_SRC_LSP_MAY_MEAN_HPP
#define ULSP_ENGINE_SRC_LSP_MAY_MEAN_HPP

#include "index/workspace_words.hpp"
#include "lsp/navigation.hpp"

#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {

/// A text that writes the name.
struct Writer {
    const FileFacts& facts;
    const Context& ctx; // the text's, with a snapshot
    std::string_view text;
    const analysis::extract::ExtractionRules& rules;
    /// It was written before the symbol was, and nothing hands the module of that on whole.
    bool before = false;
};

/// What stands before a name: `m` of `m.run`, `shop::till` of `shop::till::run`.
struct Behind {
    std::string_view receiver; // `?`: no name, and no path of names
    bool path = false;         // it says where the name is, and is no value
};

/// The modules that the imports of a text take `name` from, whatever they call it.
std::vector<std::string_view> modules_of(const FileFacts& facts, std::string_view name);

class MayMean {
public:
    /// About `symbol`, asked of the texts of its folder, whose index is `snap`.
    MayMean(Service& service, const Symbol& symbol, const indexer::IndexSnapshot& snap,
            const std::stop_token& stop);

    const std::string& language() const noexcept { return language_; }

    bool member() const noexcept { return member_; }

    bool type() const noexcept { return type_; }

    /// Whether it is what a place wants of a method and a field of one name (means_a_method()).
    bool is_as_meant(std::optional<bool> method) const;

    /// The name, with nothing before it.
    bool bare(const Writer& in);

    /// Of a member `x.run` that is no member of what the code around it is of.
    bool behind(const Writer& in, const Behind& what);

    /// The text loads a module where it uses it, or hands the symbol's on whole: what it calls the
    /// module from then on nobody says.
    bool holds_the_module(const Writer& in);

    /// Whether a saved file does.
    bool held_by_a_file();

    /// One of `modules`, as an import writes them, is called what the symbol's file is.
    bool names_its_file(const std::vector<std::string_view>& modules) const;

private:
    /// Whether what one of `modules` names may be of this workspace, documents that were never
    /// saved too.
    bool here(const Writer& in, const std::vector<std::string_view>& modules);
    /// `root` is what a statement calls a module of this workspace without a name for it in the
    /// facts: Go's `import "shop/till"`, Dart's `import 'till.dart' as till`.
    bool calls_a_module(const Writer& in, std::string_view root);
    /// `path` begins with, or ends, the package that the symbol's file is of.
    bool in_its_package(std::string_view path) const;
    /// A type or a module of the workspace is called `name`.
    bool scope_named(std::string_view name) const;
    /// The same of a root that means a module by itself, `crate`, `window`.
    static bool names_a_root(std::string_view root, const Behind& what, std::string_view language);
    /// A type has a member that is called as the symbol is: one of the index, or of the text.
    bool of_a_type_too(const FileFacts& facts);
    /// Whether module `spec` may export the symbol by its name.
    bool may_export(const Writer& in, std::string_view spec);

    Service& service_;
    const Symbol& symbol_;
    const indexer::IndexSnapshot& snap_;
    std::stop_token stop_;
    std::string language_;
    std::string package_;
    std::string path_;                 // of the symbol's file in its folder
    const FileFacts* facts_ = nullptr; // of that, which the symbol holds
    std::uint32_t def_ = kNone;
    bool member_ = false;
    bool nested_ = false;
    bool type_ = false;
    bool of_values_ = false;                         // indexer::had_by_values()
    std::unique_ptr<indexer::WorkspaceWords> words_; // of the symbol's language
    std::optional<bool> indexed_member_;             // of_a_type_too() of the index
    /// Whether a module is of the workspace, by the directory that writes it: scripts alone.
    std::map<std::pair<std::string, std::string>, bool> found_;
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_MAY_MEAN_HPP
