// Taking the home directory and the user name out of text that `ulsp report
// --include-paths` writes (docs/engine/crash-reports.md).
#ifndef ULSP_ENGINE_SRC_REPORT_REDACTOR_HPP
#define ULSP_ENGINE_SRC_REPORT_REDACTOR_HPP

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::report {

/// Takes the home directories and the user name out of text. A Windows home
/// ("C:\\Users\\Ann") matches as Windows compares names: in any case
/// (CompareStringOrdinal on Windows, `simple_fold` elsewhere) and with either
/// separator. A POSIX one exactly.
class Redactor {
public:
    /// `homes`: every spelling of every home directory, as written and resolved
    /// (HOME, USERPROFILE; macOS's /var is /private/var). Each becomes "~".
    /// `users`: every spelling of the account name (USER, LOGNAME, USERNAME may
    /// each differ). Each, as a word of its own, becomes "<user>".
    Redactor(std::vector<std::string> homes, std::vector<std::string> users);

    std::string operator()(std::string text) const;

private:
    std::vector<std::string> homes_; // longest first: one may contain another
    std::vector<std::string> users_; // longest first, as homes_
};

/// Reads one environment variable; nullopt when it is unset or empty.
using Environment = std::function<std::optional<std::string>(std::string_view name)>;

/// The redactor for this user as `environment` names them: HOME and USERPROFILE,
/// each as written and resolved, and every one of USER, LOGNAME and USERNAME that
/// is set (with none set, the last part of the first home).
Redactor redactor_for(const Environment& environment);

/// Unicode simple case folding (CaseFolding.txt, status C and S) for ASCII,
/// Latin-1, Latin Extended-A, Greek and Cyrillic. Anything else folds to itself;
/// on Windows the system's own comparison covers every script.
char32_t simple_fold(char32_t c) noexcept;

} // namespace ulsp::report

#endif // ULSP_ENGINE_SRC_REPORT_REDACTOR_HPP
