// POSIX shell quoting for a command line ulsp prints or writes for something
// else to run (a hook, a `next:` suggestion): one argument stays one word.
#ifndef ULSP_ENGINE_CORE_SHELL_WORD_HPP
#define ULSP_ENGINE_CORE_SHELL_WORD_HPP

#include <string>
#include <string_view>

namespace ulsp::core {

/// `word` as one POSIX shell word: unchanged when every byte is safe,
/// single-quoted otherwise (an embedded ' becomes '\'').
std::string shell_word(std::string_view word);

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_SHELL_WORD_HPP
