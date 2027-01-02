// Locals and parameters, for every method that asks what a name means: one
// path for each language with a locals query (analysis/parse/local_names.hpp).
// The index has no row for them, so their document answers alone, from its
// buffer. What a name means that is no local is navigation.hpp's to say.
#ifndef ULSP_ENGINE_SRC_LSP_LOCALS_HPP
#define ULSP_ENGINE_SRC_LSP_LOCALS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/local_names.hpp"
#include "lsp/documents.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <stop_token>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {

/// Named through its type or an instance of it, in every file that sees the type:
/// `Conf.LIMIT`, `Color.RED`, `self.side`.
bool of_a_type(const analysis::extract::FileFacts& facts, std::uint32_t def);

struct Local {
    ViewPtr view; // keeps `names`
    const analysis::parse::LocalNames* names = nullptr;
    /// Into names->variables().
    std::uint32_t variable = analysis::parse::LocalNames::kNoVariable;
    /// The name under the cursor.
    analysis::extract::Span span;
    /// Its row in the facts' definitions when it is one too: a function or a
    /// constant written in a function. kNone: a plain local.
    std::uint32_t def = analysis::extract::kNone;
    /// A definition that other files may name: one of the file's own, a parameter that
    /// is a property, a constant of a Python class. The scopes prove its uses in this file, the
    /// index has the rest.
    bool shared = false;
    /// Such a one that is named through its type: of_a_type(), and what else the body of a class of
    /// Python has, a class.
    bool of_type = false;

    const analysis::parse::LocalNames::Variable& meant() const {
        return names->variables()[variable];
    }

    analysis::extract::Span declaration() const {
        const auto& v = meant();
        return {v.position, v.position + static_cast<std::uint32_t>(v.name.size())};
    }

    /// Every place that means it, its declaration too, by position.
    std::vector<const analysis::parse::LocalNames::Use*> uses() const;
};

/// Where a document declares its names, in the order that they are asked for: of each version once
/// (DocView::declared), for an answer may ask at every reference of it.
struct DeclaredNames {
    DeclaredNames(const analysis::extract::FileFacts& facts,
                  const analysis::parse::LocalNames* names);

    using Placed = std::pair<std::uint32_t, std::uint32_t>; // where the name begins, and the row

    /// The definitions whose name begins at `position`, ascending.
    std::span<const Placed> at(std::uint32_t position) const;

    /// Those called `name`, in the order of the text.
    std::span<const std::uint32_t> called(std::string_view name) const;

    /// Whether `position` is in a statement that imports.
    bool imports(std::uint32_t position) const;

    /// The uses of a variable of the document's names, by position.
    std::span<const analysis::parse::LocalNames::Use* const> uses(std::uint32_t variable) const;

    /// The statements that import something by `name`.
    std::span<const analysis::extract::Span> binding(std::string_view name) const;

    /// The references that write `name` as a member of some value, `till.name`.
    std::span<const std::uint32_t> members(std::string_view name) const;

    /// Whether a function or a class of the name, written in a function, stands between `local`
    /// and its use at `offset`: `function f(run) { function run() {} run(); }`.
    bool hide(const analysis::parse::LocalNames::Variable& local, std::uint32_t offset) const;

private:
    const analysis::parse::LocalNames* names_;
    std::vector<Placed> at_;
    std::unordered_map<std::string_view, std::vector<std::uint32_t>> called_;
    /// By where they begin; each ends where the last of those up to it does.
    std::vector<analysis::extract::Span> imports_;
    std::unordered_map<std::string_view, std::vector<analysis::extract::Span>> binding_;
    std::unordered_map<std::string_view, std::vector<std::uint32_t>> members_;
    /// By variable, those of each from first_[variable] on.
    std::vector<const analysis::parse::LocalNames::Use*> uses_;
    std::vector<std::uint32_t> first_;
    /// Where the names begin of what a scope has of a function in it.
    std::map<std::pair<std::string_view, std::uint32_t>, std::vector<std::uint32_t>> taken_;
};

/// The local the name at `offset` means. nullopt when it means none, and for the name
/// of an import: the index knows where that comes from. So does it for a method and a class in the
/// body of a class of Python where they are defined: they are names of that for its own statements,
/// and for all others what they are in any language. `facts` are the view's.
std::optional<Local> local_at(const ViewPtr& view, const analysis::extract::FileFacts& facts,
                              std::uint32_t offset, const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_LOCALS_HPP
