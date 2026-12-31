// Which language a file is when its name does not say: `.h` is C until its
// text holds a construct only C++ has. A plugin declares those constructs as
// token sequences (`languages[].content_markers`); this finds them.
//
// Read like C-family source: comments, string and character literals, whole
// preprocessor directives and `[[attributes]]` hold no marker, so a word in a
// licence text, a message or a macro body never decides.
#ifndef ULSP_ENGINE_PLUGIN_CONTENT_MARKERS_HPP
#define ULSP_ENGINE_PLUGIN_CONTENT_MARKERS_HPP

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::plugin {

class ContentMarkers {
public:
    /// What is wrong with `marker`, to follow its quoted text; empty when
    /// nothing is. A marker is two or more tokens with one space between them,
    /// the first a word: `class * {`, `std :: *`. `*` is any one word, `...` any
    /// tokens of one statement (none, or up to a `;`, `{` or `}`) whose brackets close.
    static std::string_view problem(std::string_view marker);

    /// Throws ConfigError for a marker with a `problem`.
    explicit ContentMarkers(const std::vector<std::string>& markers);

    /// `text` holds at least one marker. Linear in `text`, and stops at the first.
    bool found_in(std::string_view text) const;

private:
    /// By its first word, what follows that in each: most tokens of a text start none.
    std::map<std::string, std::vector<std::vector<std::string>>, std::less<>> markers_;
};

} // namespace ulsp::plugin

#endif // ULSP_ENGINE_PLUGIN_CONTENT_MARKERS_HPP
