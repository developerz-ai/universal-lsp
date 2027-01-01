// Which type, module or package a name means in a file, and what it declares:
// read from the file's own definitions, then from the edges the index proved out
// of that file; of a buffer from the import that takes the name there, where the
// indexed text had another. A name that could mean two things means none.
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

/// Whether `path` is how `qualified` may be spelled from a scope around it: `shop.Store` and
/// `Store` of `acme.shop.Store`.
bool spells(std::string_view path, std::string_view qualified);

class Owners {
public:
    /// Names are looked up as `view` has them, a document of `ctx` or an edited copy of it.
    Owners(Service& service, ViewPtr view, Context ctx, std::stop_token stop);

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

    /// The one type that reference `ref` of `from`, behind `extends`, names.
    std::optional<Declared> base(const Source& from, std::uint32_t ref);

    /// `found` as an answer has it.
    Symbol symbol(const Declared& found);

    /// What the module or package that an import of `from` binds to `name` exports.
    std::vector<Declared> exported(std::string_view name, const Source& from);

    /// What the import statement `import` of the buffer `from` binds to `name`.
    std::vector<Symbol> taken(const Source& from, std::uint32_t import, std::string_view name);

    /// The type or module around `def`, `def` itself included.
    static std::optional<Declared> around(const Source& in, std::uint32_t def);

    /// A class, an interface, a type or a module: what has members.
    static bool type_kind(analysis::extract::DefKind kind) noexcept;

private:
    using Wanted = bool (*)(analysis::extract::DefKind);

    std::optional<Declared> lookup(std::string_view path, const Source& from, Wanted wanted);
    /// The one that `path` means by its first name, `first`, which an import of `from` binds:
    /// `shop.Till` behind `import * as shop`.
    std::optional<Declared> behind_import(std::string_view first, std::string_view path,
                                          const Source& from, Wanted wanted);
    /// The context of what `from` writes; nullopt: it is in no folder. With a snapshot.
    std::optional<Context> written_in(const Source& from) const;
    std::optional<Declared> declared(const Symbol& symbol);
    Source source(std::uint32_t file);
    /// Whether `in` is a buffer with a text that was not indexed.
    bool rewritten(const Source& in) const;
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
