// Names that a program is given from outside its code: Stimulus' `click->chat#send`, in an
// attribute or in the string of a helper that writes one, and a class that a YAML file names.
#include "analysis/extract/code_words.hpp"
#include "index/name_pages.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <array>
#include <string>

namespace ulsp::indexer {

using analysis::extract::bound_by;
using analysis::extract::is_prose;

bool names_controller(std::string_view id, std::string_view path) {
    // `admin--chat-box` is admin/chat_box_controller.js.
    std::string file;
    for (std::size_t i = 0; i < id.size(); ++i) {
        const bool directory = id.substr(i).starts_with("--");
        file += directory ? '/' : id[i] == '-' ? '_' : id[i];
        i += directory ? 1U : 0U;
    }
    std::string of(path.substr(0, path.rfind('.')));
    std::ranges::replace(of, '-', '_');
    file += "_controller";
    return of.ends_with(file) &&
           (of.size() == file.size() || of[of.size() - file.size() - 1] == '/');
}

std::optional<NameVerdict> FileNames::by_binding(const NameSubject& subject, std::uint32_t begin,
                                                 std::uint32_t end) {
    const auto id = bound_by(text_, begin, end - begin);
    if (id.empty() || speech(subject.language) != speech("typescript")) {
        return std::nullopt;
    }
    const auto is_it = [&](std::uint32_t file) {
        return names_controller(id, snap_.files()[file]->path);
    };
    if (!subject.member ||
        syntax().node(begin, end).type.find("comment") != std::string_view::npos) {
        return NameVerdict::explained;
    }
    // Its own, or one that the controller inherits: explained only where that one has another.
    const bool another = std::ranges::none_of(subject.files, is_it) &&
                         std::ranges::any_of(subject.namesakes(), [&](const Namesake& other) {
                             return is_it(snap_.row_file(other.first));
                         });
    return another ? NameVerdict::explained : NameVerdict::open;
}

/// The path up to the name at [begin, end) of a YAML scalar that is a path of constants and nothing
/// else, `Shop::Sweep` or the `Shop` of it; "" for any other.
static std::string_view constant_path(std::string_view text, std::size_t begin, std::size_t end) {
    std::size_t rest = end;
    while (text.substr(rest, 2) == "::") {
        rest += 2;
        while (rest < text.size() && name_byte(text[rest])) {
            ++rest;
        }
    }
    while (begin > 1 && text.substr(begin - 2, 2) == "::") {
        begin -= 2;
        while (begin > 0 && name_byte(text[begin - 1])) {
            --begin;
        }
    }
    const auto quote = [&](std::size_t at) {
        return at < text.size() && (text[at] == '"' || text[at] == '\'');
    };
    const std::size_t first = begin > 0 && quote(begin - 1) ? begin - 1 : begin;
    const std::size_t last = quote(rest) ? rest + 1 : rest;
    const auto next = text.find_first_not_of(" \t", last);
    const bool ends = next == std::string_view::npos || text[next] == '\n' || text[next] == '\r' ||
                      text[next] == '#' || text[next] == ',' || text[next] == ']' ||
                      text[next] == '}';
    // The words before it on the line would be of the same scalar: `title: Runs the Sweep`.
    const auto before = text.substr(0, first).find_last_not_of(" \t");
    const bool starts = before == std::string_view::npos ||
                        std::string_view("\n:-[,{").find(text[before]) != std::string_view::npos;
    return starts && ends && (first == begin) == (last == rest) ? text.substr(begin, end - begin)
                                                                : std::string_view{};
}

NameVerdict FileNames::by_setting(const NameSubject& subject, std::uint32_t begin,
                                  std::uint32_t end) {
    auto path = constant_path(text_, begin, end);
    if (subject.member || path.empty() || !is_prose(syntax().node(begin, end).type)) {
        return NameVerdict::explained;
    }
    path.remove_prefix(path.starts_with("::") ? 2 : 0);
    if (path != subject.qualified) {
        // `Sweep` for a `Shop::Sweep`: whatever reads the file may look for it there.
        return subject.qualified.ends_with("::" + std::string(path)) ? NameVerdict::quoted
                                                                     : NameVerdict::explained;
    }
    // The key says whether it is a class or a word that is spelled like one.
    const auto line = text_.substr(0, begin).rfind('\n') + 1; // npos + 1 is 0
    const auto before = text_.substr(line, begin - line);
    const auto key = before.substr(0, std::min(before.find(':'), before.size()));
    constexpr std::array<std::string_view, 6> names_one{"class", "job",     "worker",
                                                        "model", "service", "handler"};
    return std::ranges::any_of(names_one,
                               [&](auto word) { return key.find(word) != std::string_view::npos; })
               ? NameVerdict::open
               : NameVerdict::quoted;
}

} // namespace ulsp::indexer
