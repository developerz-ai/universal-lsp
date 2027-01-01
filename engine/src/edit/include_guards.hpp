// `#if __has_include("till.h")`: a directive that asks for a header. With another answer the
// include below it is gone, and nothing says so.
#ifndef ULSP_ENGINE_SRC_EDIT_INCLUDE_GUARDS_HPP
#define ULSP_ENGINE_SRC_EDIT_INCLUDE_GUARDS_HPP

#include "edit/move_leads.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::edit::detail {

/// `text` from its first word or sign on: without the blanks, the comments and the ends of lines
/// before it, those that a backslash joins to the next too.
std::string_view from_token(std::string_view text);

struct IncludeGuard {
    std::string_view spec;
    bool angled = false;     // `__has_include(<till.h>)`
    std::uint32_t begin = 0; // where `spec` stands
};

/// Those of one file, read once and when one is first asked for.
class IncludeGuards {
public:
    /// All of it outlives this: `facts` are of `text`, the file that is at `importer` now.
    IncludeGuards(const Layouts& layouts, const analysis::extract::FileFacts& facts,
                  std::string_view text, std::string_view importer)
        : layouts_(layouts), facts_(facts), text_(text), importer_(importer) {}

    /// Those that lead to `target`, indexed or not, each by its own quotes or brackets: `"till.h"`
    /// may be another file than `<till.h>`.
    const std::vector<IncludeGuard>& to(std::string_view target);

private:
    void read();

    const Layouts& layouts_;
    const analysis::extract::FileFacts& facts_;
    std::string_view text_;
    std::string_view importer_;
    std::map<std::string, std::vector<IncludeGuard>, std::less<>> by_target_;
    bool is_read_ = false;
};

} // namespace ulsp::edit::detail

#endif // ULSP_ENGINE_SRC_EDIT_INCLUDE_GUARDS_HPP
