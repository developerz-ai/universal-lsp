// Taking the home directory and the user name out of text that `ulsp report
// --include-paths` writes (docs/engine/crash-reports.md).
#ifndef ULSP_ENGINE_SRC_REPORT_REDACTOR_HPP
#define ULSP_ENGINE_SRC_REPORT_REDACTOR_HPP

#include <string>
#include <utility>

namespace ulsp::report {

/// Takes the home directory and the user name out of text. A Windows home
/// ("C:\\Users\\Ann") matches as Windows compares names: in any case, Unicode
/// simple case folding included, and with either separator. A POSIX one exactly.
class Redactor {
public:
    /// `resolved`: the home directory with its links resolved, when that is
    /// another spelling of it (macOS: /var is /private/var).
    Redactor(std::string home, std::string user, std::string resolved = {})
        : home_(std::move(home)), user_(std::move(user)), resolved_(std::move(resolved)) {}

    std::string operator()(std::string text) const;

private:
    std::string home_;     // becomes "~"
    std::string user_;     // as a word of its own becomes "<user>"
    std::string resolved_; // becomes "~" too
};

/// Unicode simple case folding (CaseFolding.txt, status C and S) for ASCII,
/// Latin-1 and Latin Extended-A: the letters of Western and Central European
/// profile names. Anything else folds to itself.
char32_t simple_fold(char32_t c) noexcept;

} // namespace ulsp::report

#endif // ULSP_ENGINE_SRC_REPORT_REDACTOR_HPP
