// Shell quoting for a command line ulsp prints or writes for something else to
// run (a hook, a `next:` suggestion, `ulsp report`'s gh command): one argument
// stays one word.
#ifndef ULSP_ENGINE_CORE_SHELL_WORD_HPP
#define ULSP_ENGINE_CORE_SHELL_WORD_HPP

#include <string>
#include <string_view>

namespace ulsp::core {

/// `word` as one POSIX shell word: unchanged when every byte is safe,
/// single-quoted otherwise (an embedded ' becomes '\'').
std::string shell_word(std::string_view word);

/// `word` as one PowerShell argument: single-quoted, each character PowerShell
/// takes for a single quote doubled — ' and the typographic U+2018..U+201B (a
/// backslash escapes nothing there).
std::string powershell_word(std::string_view word);

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_SHELL_WORD_HPP
