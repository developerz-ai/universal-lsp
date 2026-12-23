// Which type, module or package a name means in a file, and what it declares:
// read from the file's own definitions, then from the edges the index proved out
// of that file. A name that could mean two things means none.
#ifndef ULSP_ENGINE_SRC_LSP_OWNERS_HPP
#define ULSP_ENGINE_SRC_LSP_OWNERS_HPP

#include "lsp/navigation.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <stop_token>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// A file's facts: an open buffer's, else the indexed ones.
struct Source {
    const FileFacts* facts = nullptr;
    std::optional<std::uint32_t> file; // in the snapshot
    ViewPtr view;                      // the buffer; null for an indexed file
};

/// A definition of one.
struct Declared {
    Source in;
    std::uint32_t def = kNone;

    std::string_view name() const { return in.facts->str(in.facts->defs.name[def]); }

    std::string_view qualified() const { return in.facts->str(in.facts->defs.qualified_name[def]); }

    analysis::extract::DefKind kind() const { return in.facts->defs.kind[def]; }
};

class Owners {
public:
    /// Names are looked up as `view`, an edited copy of an open document, has them.
    Owners(Service& service, ViewPtr view, std::stop_token stop);

    const Source& here() const noexcept { return here_; }

    /// The snapshot that `Source::file` is of.
    const Context& context() const noexcept { return ctx_; }

    /// The one type or module that `path` (`Store`, `shop::Store`) means in `from`.
    std::optional<Declared> named(std::string_view path, const Source& from);

    /// The one function that a call of `name` in `from` is of.
    std::optional<Declared> function(std::string_view name, const Source& from);

    /// What `owner` itself declares, in every file that may.
    std::vector<Declared> members(const Declared& owner);

    /// The bases `owner` names that are proven.
    std::vector<Declared> bases(const Declared& owner);

    /// What the module or package that an import of `from` binds to `name` exports.
    std::vector<Declared> exported(std::string_view name, const Source& from);

    /// The type or module around `def`, `def` itself included.
    static std::optional<Declared> around(const Source& in, std::uint32_t def);

    /// A class, an interface, a type or a module: what has members.
    static bool type_kind(analysis::extract::DefKind kind) noexcept;

private:
    using Wanted = bool (*)(analysis::extract::DefKind);

    std::optional<Declared> lookup(std::string_view path, const Source& from, Wanted wanted);
    Source source(std::uint32_t file);
    std::optional<Declared> declared(Row row);
    const analysis::extract::ExtractionRules* rules(const Source& in) const;

    Service& service_;
    Context ctx_;
    std::stop_token stop_;
    Source here_;
    std::map<std::uint32_t, Source> sources_;
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_OWNERS_HPP
