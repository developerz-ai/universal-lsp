// Renaming a local or a parameter. Its document says every place that means it
// (locals.hpp); what is left to prove is that the new name means it there too,
// and that no other name changes its meaning. That is checked on the answer: the
// edits are made on a copy, read again, and each name must mean what it meant.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_LOCAL_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_LOCAL_HPP

#include "lsp/navigation.hpp"

#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

struct Edit {
    Places::Text text;
    analysis::extract::Span span;
    std::string replacement;
};

/// The variable that `symbol` is. Throws `InvariantError` for one that is none.
const Local& local_of(const Symbol& symbol);

[[noreturn]] void refuse_local(std::string problem, std::string fix);

/// `uri:line` of a place, 1-based.
std::string line_in(const Places::Text& text, std::uint32_t offset);

/// `places` as a refusal lists them.
std::string first_ten(const std::vector<std::string>& places);

/// How a label spells the parameter: `total` for PHP's `$total` and Ruby's `:total`.
std::string_view bare_name(std::string_view name);

/// What a use is written as, and where in it the new name stands.
struct Written {
    std::string text;
    std::uint32_t name_at = 0;
};

/// `form` with `{old}` and `{new}` filled in, `{old}: {new}` for the `total` of
/// `{ total }`, which is a key as well; the new name alone for an empty one.
Written written(std::string_view form, std::string_view old_name, std::string_view new_name);

/// Renames `local` on a copy of its document and reads that again: throws
/// `RequestFailed` when it no longer parses as it did, or when any name in it then
/// means another thing.
void check_scopes(const Local& local, const Places::Text& text, std::string_view new_name,
                  const std::stop_token& stop);

/// Throws `RequestFailed` for a local that no name can be given, naming why.
void check_local_rename(Service& service, const Symbol& symbol, const std::stop_token& stop);

/// The edits that call the local `symbol` `new_name`, its document's and those of
/// the calls that name it. Throws `RequestFailed`, naming the places, when one is
/// not proven or the new name would mean something else.
std::vector<Edit> rename_local(Service& service, Places& places, const Symbol& symbol,
                               std::string_view new_name, const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_LOCAL_HPP
