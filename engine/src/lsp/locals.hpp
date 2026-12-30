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
#include <stop_token>
#include <string_view>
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

/// For who asks at many places where a document writes a name: its definitions and imports are
/// gone through once, and the definitions once more for each name.
class LocalsAt {
public:
    /// `facts` are the view's, and must outlive it.
    LocalsAt(ViewPtr view, const analysis::extract::FileFacts& facts, const std::stop_token& stop);

    /// The local the name at `offset` means. nullopt when it means none, and for the name
    /// of an import: the index knows where that comes from.
    std::optional<Local> at(std::uint32_t offset);

private:
    using Names = analysis::parse::LocalNames;

    /// A function or a class written in a function, whose name is taken in all of `scope`.
    struct Taken {
        std::uint32_t scope = 0;
        std::uint32_t position = 0; // of the name
    };

    const std::vector<Taken>& taken(std::string_view name);
    bool hidden(const Names::Variable& local, std::uint32_t offset);

    ViewPtr view_;
    const analysis::extract::FileFacts& facts_;
    const Names* names_;
    /// Of each definition, by where its name begins.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> named_;
    std::vector<analysis::extract::Span> imports_;         // by where they begin
    std::map<std::string_view, std::vector<Taken>> taken_; // by scope
};

/// The same of one place.
std::optional<Local> local_at(const ViewPtr& view, const analysis::extract::FileFacts& facts,
                              std::uint32_t offset, const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_LOCALS_HPP
