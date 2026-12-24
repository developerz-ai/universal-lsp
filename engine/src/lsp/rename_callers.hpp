// Which files may call a function whose parameter is renamed, and name the parameter there.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_CALLERS_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_CALLERS_HPP

#include "lsp/type_imports.hpp"

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

using Names = std::set<std::string, std::less<>>;

/// What a rename asks of the function whose parameter it renames.
struct Function {
    std::uint32_t def = kNone;
    std::uint32_t type = kNone; // the one it is declared in, or makes
    bool constructs = false;
    Names called;           // what a call of it can be written with
    Names heirs;            // the types that have its constructor of theirs
    bool ambiguous = false; // another function of its name takes a parameter of this one's
};

/// What a language calls a function that makes an object.
bool constructor_name(std::string_view name);

/// What hands on a table, whose keys are labels: `total(**opts)`, PHP's `total(...$opts)`.
/// Empty where no call can.
std::string_view table_token(std::string_view language);

/// Where `view` hands on a table as arguments of a call.
std::vector<std::uint32_t> tables_given(const DocView& view, std::string_view language);

/// Whether a field or a variable of the workspace has a name, so that a call of it may be one
/// of what it holds: `self.form_class(size=1)`.
class Holders {
public:
    Holders(const indexer::IndexSnapshot& snap, std::string_view language)
        : snap_(snap), language_(language) {}

    bool operator()(std::string_view name);

private:
    const indexer::IndexSnapshot& snap_;
    std::string language_;
    std::map<std::string, bool, std::less<>> known_;
};

/// The files that may call `function` and name `parameter`, by the words of their code: an
/// edge to the function is only there where the index placed the call.
std::vector<ViewPtr> callers(Service& service, const Context& ctx, const FileFacts& facts,
                             const Function& function, std::string_view parameter);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_CALLERS_HPP
