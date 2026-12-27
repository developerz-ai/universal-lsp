#include "index/name_pages.hpp"

#include "analysis/extract/code_words.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::is_page;
using analysis::extract::is_prose;
using analysis::extract::names_it;

namespace {

/// How far back a rule looks for what opened the code or the value a place is in.
constexpr std::size_t reach_back = 2000;

/// A script can be longer.
constexpr std::size_t script_back = std::size_t{64} * 1024;

template <std::size_t N>
bool one_of(std::string_view word, const std::array<std::string_view, N>& words) {
    return std::ranges::find(words, word) != words.end();
}

bool blank(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

std::size_t before_blanks(std::string_view text, std::size_t at) {
    while (at > 0 && blank(text[at - 1])) {
        --at;
    }
    return at;
}

/// The name bytes that end at `end`.
std::string_view word_before(std::string_view text, std::size_t end) {
    std::size_t begin = end;
    while (begin > 0 && name_byte(text[begin - 1])) {
        --begin;
    }
    return text.substr(begin, end - begin);
}

/// The groups whose values a template in an `.html` file shows: Jinja, Go's html/template,
/// Thymeleaf, Tera, Liquid.
bool fills_templates(std::string_view group) {
    constexpr std::array<std::string_view, 10> groups{"python", "go",   "rust",   "java",  "csharp",
                                                      "php",    "ruby", "elixir", "swift", "perl"};
    return one_of(group, groups);
}

/// The callee of the innermost open call around `at`, and where its parenthesis is.
struct OpenCall {
    std::string_view callee;
    std::size_t at = 0; // 0: there is none
};

OpenCall open_call(std::string_view text, std::size_t at) {
    std::size_t closed = 0;
    for (std::size_t i = at; i > 0 && at - i < reach_back; --i) {
        const char c = text[i - 1];
        if (c == ')') {
            ++closed;
        } else if (c == '(' && closed > 0) {
            --closed;
        } else if (c == '(') {
            return {word_before(text, before_blanks(text, i - 1)), i - 1};
        }
    }
    return {};
}

/// A string of a program, no comment and no text of a page.
bool is_string(std::string_view type) {
    return is_prose(type) && type.find("comment") == std::string_view::npos && type != "jsx_text" &&
           type != "text" && type != "inline" && type != "content";
}

bool is_sheet(std::string_view language) {
    return speech(language) == speech("css");
}

bool names_a_sheet(std::string_view spec) {
    constexpr std::array<std::string_view, 5> endings{".css", ".scss", ".sass", ".less", ".styl"};
    return std::ranges::any_of(endings, [&](std::string_view e) { return spec.ends_with(e); });
}

} // namespace

bool is_data(std::string_view language) {
    constexpr std::array<std::string_view, 9> data{"json",    "yaml", "toml", "markdown",  "proto",
                                                   "graphql", "sql",  "hcl",  "dockerfile"};
    return one_of(language, data);
}

bool uses_names_of(std::string_view language, std::string_view group) {
    if (group == speech("css")) {
        return !is_data(language);
    }
    if (group == speech("typescript")) {
        // A `~H` in it; `data: { action: "click->chat#send" }`, `onclick: "go()"`.
        return is_page(language) || language == "elixir" || language == "ruby";
    }
    if (language == "yaml") {
        return group == speech("ruby"); // `class: SweepJob`
    }
    return language == "html" && fills_templates(group);
}

bool words_are_whole(std::string_view language, std::string_view group) {
    return (is_page(language) && language != "php") || language == "yaml" ||
           (language == "ruby" && group == speech("typescript"));
}

bool in_template_code(std::string_view text, std::size_t at, bool in_script) {
    std::size_t braces = 0;
    bool tag_closed = false; // `%>`, `?>`
    for (std::size_t i = at; i > 0 && at - i < reach_back; --i) {
        const char c = text[i - 1];
        const char before = i > 1 ? text[i - 2] : '\0';
        const char after = i < text.size() ? text[i] : '\0';
        if (c == '}') {
            ++braces;
        } else if (c == '{' && braces > 0) {
            --braces;
        } else if (c == '{') {
            if (after == '#' && before != '{') {
                return false; // Jinja's comment
            }
            if (before == '{') {
                return after != '!' && !text.substr(i).starts_with("--");
            }
            const bool interpolated =
                std::string_view("$#*@~").find(before) != std::string_view::npos;
            if (after == '%' || after == '!' || (interpolated && !in_script)) {
                return true;
            }
        } else if (c == '>' && (before == '%' || before == '?')) {
            tag_closed = true;
        } else if (c == '<' && (after == '%' || after == '?') && !tag_closed) {
            return true;
        }
    }
    // `@if (total > 1)`: Blade's, Razor's and Angular's. An address has a name before its `@`.
    for (auto call = open_call(text, at); call.at != 0 && !in_script;
         call = open_call(text, call.at)) {
        const auto word = static_cast<std::size_t>(call.callee.data() - text.data());
        if (!call.callee.empty() && word > 0 && text[word - 1] == '@' &&
            (word == 1 || !name_byte(text[word - 2]))) {
            return true;
        }
    }
    return false;
}

/// Where the template code that ends at `end` begins, `<?= $a ?>` or Blade's `{{ $a > 1 }}`:
/// its brackets and quotes are none of the markup around it. `end` when none ends there.
static std::size_t before_template_code(std::string_view text, std::size_t end) {
    using Brackets = std::pair<std::string_view, std::string_view>;
    constexpr std::array<Brackets, 3> code{{{"<?", "?>"}, {"{{", "}}"}, {"{!!", "!!}"}}};
    const auto from = end - std::min(end, reach_back);
    const auto before = text.substr(from, end - from);
    for (const auto& [open, close] : code) {
        if (!before.ends_with(close)) {
            continue;
        }
        const auto inside = before.substr(0, before.size() - close.size());
        const auto begin = inside.rfind(open);
        if (begin != std::string_view::npos &&
            inside.find(close, begin) == std::string_view::npos) {
            return from + begin;
        }
    }
    return end;
}

std::string_view attribute_of_text(std::string_view text, std::size_t at) {
    std::size_t twice = 0; // the double quotes passed
    std::size_t once = 0;
    for (std::size_t i = at; i > 0 && at - i < reach_back; --i) {
        i = before_template_code(text, i);
        if (i == 0) {
            break;
        }
        const char c = text[i - 1];
        const bool outside = twice % 2 == 0 && once % 2 == 0;
        if (outside &&
            (c == '<' || (c == '>' && i > 1 && text[i - 2] != '-' && text[i - 2] != '='))) {
            return {};
        }
        if (c != '"' && c != '\'') {
            continue;
        }
        auto& passed = c == '"' ? twice : once;
        const auto equals = before_blanks(text, i - 1);
        if (passed == 0 && equals > 0 && text[equals - 1] == '=') {
            const auto end = before_blanks(text, equals - 1);
            const auto begin = text.find_last_of(" \t\r\n\"'<>=", end == 0 ? 0 : end - 1);
            const auto from = begin == std::string_view::npos ? 0 : begin + 1;
            if (from < end) {
                return text.substr(from, end - from);
            }
        }
        ++passed;
    }
    return {};
}

bool in_script_element(std::string_view text, std::size_t at) {
    const auto from = at < script_back ? 0 : at - script_back;
    const auto before = text.substr(from, at - from);
    const auto opened = before.rfind("<script");
    if (opened == std::string_view::npos) {
        return false;
    }
    const auto closed = before.rfind("</script");
    return (closed == std::string_view::npos || closed < opened) &&
           before.find('>', opened) != std::string_view::npos;
}

bool plain_attribute(std::string_view attribute) {
    constexpr std::array<std::string_view, 42> plain{
        "accept",   "action",  "alt",       "autocomplete", "charset",     "class",  "className",
        "colspan",  "cols",    "content",   "coords",       "crossorigin", "d",      "datetime",
        "dir",      "enctype", "fill",      "for",          "headers",     "height", "href",
        "hreflang", "id",      "integrity", "label",        "lang",        "max",    "media",
        "method",   "min",     "name",      "pattern",      "placeholder", "rel",    "role",
        "src",      "srcset",  "style",     "title",        "type",        "value",  "width"};
    return one_of(attribute, plain) || attribute.starts_with("aria-");
}

bool in_class_list_call(std::string_view text, std::size_t at) {
    constexpr std::array<std::string_view, 7> joins{"clsx", "cn",      "cx",    "cva",
                                                    "tv",   "twMerge", "twJoin"};
    for (auto call = open_call(text, at); call.at != 0; call = open_call(text, call.at)) {
        if (one_of(call.callee, joins) || call.callee.find("class") != std::string_view::npos ||
            call.callee.find("Class") != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

bool FileNames::apart(const NameSubject& subject) const {
    if (subject.page_name == PageName::none) {
        return speech(language_->id()) != speech(subject.language);
    }
    return !is_sheet(language_->id()) || !is_sheet(subject.language);
}

NameVerdict FileNames::by_page(const NameSubject& subject, std::uint32_t begin, std::uint32_t end) {
    if (subject.page_name != PageName::none) {
        return class_or_id(subject, begin, end);
    }
    if (language_->id() == "yaml") {
        return by_setting(subject, begin, end);
    }
    if (const auto bound = by_binding(subject, begin, end)) {
        return *bound;
    }
    // Hundreds of methods have one name, and each asks it of the same place.
    if (!guest_ || guest_->begin != begin || guest_->end != end ||
        guest_->language != subject.language) {
        guest_ = {begin, end, subject.language, guest(subject.language, begin, end)};
    }
    return guest_->verdict;
}

/// A class or an id is spelled in an attribute or in a string, whatever the language.
NameVerdict FileNames::class_or_id(const NameSubject& subject, std::uint32_t begin,
                                   std::uint32_t end) {
    const auto is = [&](std::size_t at, char c) { return at < text_.size() && text_[at] == c; };
    if (is(end, '-') || (begin > 0 && is(begin - 1, '-'))) {
        return NameVerdict::explained; // `btn-primary`
    }
    const auto node = syntax().node(begin, end);
    const bool element = subject.page_name == PageName::element;
    const auto defined = by_definition(subject, begin);
    if (defined && (*defined != NameVerdict::explained || (element && !is_sheet(node.language)))) {
        return *defined;
    }
    if (const auto ref = reference(subject.name, begin);
        ref && reach(subject, facts_->refs.enclosing[*ref]).subject) {
        return NameVerdict::known; // `var(--gap)` in the `<style>` that sets it
    }
    if (node.type.find("comment") != std::string_view::npos) {
        return NameVerdict::explained;
    }
    if (is_sheet(node.language)) {
        // `#main { }` is about the element of that id, `@extend .btn` about the class.
        const bool id = begin > 0 && is(begin - 1, '#');
        return (element ? id : !defined) ? NameVerdict::open : NameVerdict::explained;
    }
    const bool unparsed = language_->id() == "php" && node.type == "text";
    const auto attribute = unparsed ? SyntaxAttribute{attribute_of_text(text_, begin), true}
                                    : syntax().attribute(begin);
    if (!attribute.name.empty()) {
        const bool classes = attribute.name.find("class") != std::string_view::npos ||
                             attribute.name.find("Class") != std::string_view::npos;
        const bool names = subject.page_name == PageName::class_
                               ? classes || !plain_attribute(attribute.name)
                               : attribute.name != "class";
        // Svelte's `class:btn={on}` has it in the attribute's name.
        return names && (attribute.value || classes) ? NameVerdict::open : NameVerdict::explained;
    }
    // A script this page's grammar leaves unread: `querySelector('.btn')` in an ERB view.
    const bool unread =
        is_page(node.language) &&
        (node.type.find("raw_text") != std::string_view::npos || in_script_element(text_, begin));
    if (is_string(node.type) || unread) {
        return NameVerdict::open;
    }
    if (is_prose(node.type)) { // the text of a page
        const bool code = (unparsed || language_->id() == "html") &&
                          in_template_code(text_, begin, in_script_element(text_, begin));
        return code ? NameVerdict::open : NameVerdict::explained;
    }
    constexpr std::array<std::string_view, 3> symbols{"symbol", "atom", "kwd"};
    const bool symbol =
        begin > 0 && is(begin - 1, ':') && std::ranges::any_of(symbols, [&](std::string_view type) {
            return node.type.find(type) != std::string_view::npos;
        });
    return symbol || reads_a_sheet(begin) || in_class_list_call(text_, begin)
               ? NameVerdict::open
               : NameVerdict::explained;
}

/// Whether a name at `begin` may be a class by a CSS module: `import styles from
/// './card.module.css'` and `styles.btn`, `const { btn } = styles`, Vue's `$style.btn`.
bool FileNames::reads_a_sheet(std::uint32_t begin) const {
    const auto& imports = facts_->imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        if (imports.bound_count[i] != 0 && names_a_sheet(facts_->str(imports.spec[i]))) {
            return true;
        }
    }
    return text_.substr(0, begin).ends_with("$style.");
}

/// A name of a language that is not the file's.
NameVerdict FileNames::guest(std::string_view language, std::uint32_t begin, std::uint32_t end) {
    const std::string_view here = language_->id();
    const bool script = speech(language) == speech("typescript");
    if (is_sheet(language)) {
        return NameVerdict::explained; // SCSS's `$gap` and `@mixin card` are its own
    }
    const auto node = syntax().node(begin, end);
    if (node.type.find("comment") != std::string_view::npos) {
        return NameVerdict::explained;
    }
    const auto spelled = [&] {
        return is_prose(node.type) && names_it(text_, begin, end - begin) ? NameVerdict::quoted
                                                                          : NameVerdict::explained;
    };
    if (!script) { // in an `.html`, which has code of its own in its scripts
        return in_template_code(text_, begin, in_script_element(text_, begin)) ? NameVerdict::open
                                                                               : spelled();
    }
    const bool called = end < text_.size() && text_[end] == '(';
    const bool markup = is_page(node.language) && (here != "php" || node.type == "text");
    if (!markup) {
        // The page's own program: `link_to "Go", "#", onclick: "go()"`. A string of a program
        // that makes no page itself (`"send"`) names a method of its own language.
        return called && is_string(node.type) ? NameVerdict::open
               : here == "ruby"               ? NameVerdict::explained
                                              : spelled();
    }
    if (in_script_element(text_, begin) || in_template_code(text_, begin, false)) {
        return NameVerdict::open;
    }
    const auto attribute =
        here == "php" ? attribute_of_text(text_, begin) : syntax().attribute(begin).name;
    return !attribute.empty() && (called || !plain_attribute(attribute)) ? NameVerdict::open
                                                                         : spelled();
}

/// A name of the page's own language that stands in its markup.
std::optional<NameVerdict> FileNames::in_markup(const NameSubject& subject, const Place& place,
                                                std::uint32_t begin, std::uint32_t end) {
    const std::string_view here = language_->id();
    const auto read_as = place.language == nullptr ? std::string_view{} : place.language->id();
    if ((here == "php" && !syntax().in_page(begin, end)) ||
        (here == "elixir" && read_as != "heex")) {
        return std::nullopt; // code
    }
    const auto node = is_page(here) || here == "elixir" ? syntax().node(begin, end) : SyntaxNode{};
    if (node.language == "heex") { // `<.card>`, `<Layouts.app>`
        return node.above == "component_name" ? std::optional(NameVerdict::open) : std::nullopt;
    }
    const bool php = here == "php" && node.type == "text";
    if (!php && speech(here) != speech("typescript")) {
        return std::nullopt; // the markup of an ERB view has no Ruby in it
    }
    if (node.language.empty() || node.type.find("comment") != std::string_view::npos) {
        return std::nullopt;
    }
    const bool markup = is_page(node.language);
    // Whatever the grammar made of it: `@if (total > 1) {` is an error in HTML.
    if (markup && (php || here == "html") && in_template_code(text_, begin, false)) {
        return NameVerdict::open;
    }
    if (place.kind == Place::Kind::text || place.kind == Place::Kind::quoted) {
        if (!markup) {
            return std::nullopt; // a string of its script
        }
        const auto attribute =
            php ? attribute_of_text(text_, begin) : syntax().attribute(begin).name;
        const bool called = end < text_.size() && text_[end] == '(';
        return !attribute.empty() && (called || !plain_attribute(attribute))
                   ? std::optional(NameVerdict::open)
                   : std::nullopt;
    }
    if (!subject.member || place.kind == Place::Kind::local || in_script_element(text_, begin)) {
        return std::nullopt;
    }
    // `<cart [total]="1" (saved)="...">`, whose names are the component's.
    const auto attribute = syntax().attribute(begin);
    if (!attribute.name.empty() && !attribute.value && markup) {
        return plain_attribute(attribute.name) ? std::nullopt : std::optional(NameVerdict::open);
    }
    // `{{ total }}`, `@click="save"`: Vue reads its component's members bare.
    const bool component = subject.in_file(file_) || imports_a_file_of(subject);
    return here == "vue" && component && place.kind == Place::Kind::plain
               ? std::optional(NameVerdict::open)
               : std::nullopt;
}

bool FileNames::imports_a_file_of(const NameSubject& subject) const {
    return std::ranges::any_of(snap_.graph().out(snap_.file_node(file_)), [&](const QueryEdge& e) {
        const NodeRef& to = snap_.graph().ref(e.node);
        return e.kind == analysis::graph::EdgeKind::imports && to.row == kNoIndex &&
               subject.in_file(to.file);
    });
}

} // namespace ulsp::indexer
