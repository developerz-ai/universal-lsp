// What a reference is called on: `x` of `x.open()`, by its Tier 3 type, by the type that its
// declaration spells, or as the instance that a method runs on, a type or a module.
#ifndef ULSP_ENGINE_SRC_LSP_RECEIVERS_HPP
#define ULSP_ENGINE_SRC_LSP_RECEIVERS_HPP

#include "lsp/asked.hpp"
#include "lsp/navigation.hpp"
#include "lsp/owners.hpp"

#include <cstdint>
#include <optional>
#include <stop_token>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// Whether `word` is the object, or the type, that the code around it is of: `this`, `Self`.
bool own_word(std::string_view word, std::string_view language);

/// Whether a type of `language` may have two members of one name, of which one is the type's own:
/// `static veer()` beside `veer()`. What a member is asked of says which.
bool static_apart(std::string_view language);

/// What a member is asked of.
struct Receiver {
    std::vector<Declared> types; // one; the bases for `super`
    std::vector<Declared> exported;
    bool instance = true; // of the type, or the type itself
};

class Reader {
public:
    /// About reference `ref` of `view`, a document of `ctx`; kNone: about none.
    Reader(Service& service, const ViewPtr& view, std::uint32_t ref, const Context& ctx,
           const std::stop_token& stop)
        : owners_(service, view, ctx, stop), facts_(*owners_.here().facts), ref_(ref),
          at_(ref == kNone ? 0 : facts_.refs.range[ref].bytes.begin) {}

    /// An instance of the type that the document spells `spelled`.
    Receiver typed(std::string_view spelled) { return value(spelled, owners_.here(), {}); }

    Receiver receiver();

    /// What a call of `function` returns, a read of a field gives; `on`: the object it is of.
    Receiver result(const std::optional<Declared>& function,
                    const std::optional<Declared>& on = {});

    /// The member of `on` or of a base of it that a path step names; none when a type
    /// has two of the name that `on` does not tell apart.
    std::optional<Declared> member(const Receiver& on, std::string_view name);

    Owners& owners() { return owners_; }

    const FileFacts& facts() const { return facts_; }

    std::uint32_t enclosing() const { return facts_.refs.enclosing[ref_]; }

private:
    /// Whether what the code there calls `this` is the type.
    bool in_static() const;

    /// Whether `name` is a local there, of whatever type.
    bool variable(std::string_view name) const;

    /// The binding that `name` has there.
    analysis::extract::VisibleBinding binding(std::string_view name) const;

    /// An instance of the type that `spelled` names in `from`: `Store`, `*Store`,
    /// `Store<T>`, `Store?`; `itself`, or what `self me()` gives of it.
    Receiver value(std::string_view spelled, const Source& from,
                   const std::optional<Declared>& itself);

    /// TypeVia::member_path: `Repo find()`, `Repo . build()`; C++: `s * .m()`. Or its steps
    /// alone, from `at`.
    Receiver along(std::string_view path, std::optional<Receiver> at = {});

    Receiver base(std::string_view step);

    Owners owners_;
    const FileFacts& facts_;
    std::uint32_t ref_;
    std::uint32_t at_;
    /// Types lead to others, and round: `a() { return this.b(); }`, whose `b` gives `this.a()`.
    static constexpr int kMostResults = 32;
    int results_ = 0;
};

/// What the text says that the reference at the cursor is called on: the type of the value in front
/// of it, or the type that it names there. None where nothing says it.
std::vector<Declared> types_called_on(Asked& ask, const Cursor& cursor);

/// Whether the name at the cursor is asked of an instance, or of the type itself; one that stands
/// alone, of what the code around it is of. nullopt: nothing says.
std::optional<bool> asked_of_instance(Asked& ask, const Cursor& cursor);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RECEIVERS_HPP
