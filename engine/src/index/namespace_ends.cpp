// A namespace of PHP, C# or Scala that code names by the end of its name: `Desk\Till` below
// `use Shop\Desk`, `Desk.Till` inside `namespace Shop`. The text there has no whole name, and what
// it leads to is another symbol, so neither the scan for the name nor an edge says that it is used.
#include "analysis/parse/time_limit.hpp"
#include "engine/core/hash.hpp"
#include "index/file_text.hpp"
#include "index/known_words.hpp"
#include "index/module_spellings.hpp"
#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"
#include "index/parse_budget.hpp"
#include "index/text_lines.hpp"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::index::Row;

/// What stands between the parts of a namespace's name; 0 in a language that names none by its end.
char joint(std::string_view language) {
    return language == "php" ? '\\' : language == "csharp" || language == "scala" ? '.' : '\0';
}

/// The path that ends at `end`, `door.Desk` of `door.Desk.Till`, or the last `most` bytes of it.
std::string_view path_before(std::string_view text, std::size_t end, char joint, std::size_t most) {
    auto begin = end;
    while (begin > 0 && end - begin < most &&
           (name_byte(text[begin - 1]) || text[begin - 1] == joint)) {
        --begin;
    }
    return text.substr(begin, end - begin);
}

} // namespace

std::vector<ModuleSpelling> namespace_ends(const IndexSnapshot& snap, Row row,
                                           const NameScan& scan) {
    std::vector<ModuleSpelling> out;
    const auto& t = snap.symbols();
    const auto language = t.language(row);
    const std::string whole(t.name(row));
    const char dot = joint(language);
    const auto cut = dot == '\0' ? std::string::npos : whole.rfind(dot);
    if (t.kind[row] != analysis::graph::NodeKind::module || cut == std::string::npos) {
        return out;
    }
    const auto last = std::string_view(whole).substr(cut + 1);
    std::map<std::string, bool, std::less<>> known_there;
    // Whether the namespace has a definition `name`, or another namespace.
    const auto has = [&](std::string_view name) {
        const auto [at, fresh] = known_there.try_emplace(std::string(name), false);
        if (fresh) {
            const auto named = whole + dot + at->first;
            at->second = !named_whole(snap, name, language, named).empty() ||
                         !named_whole(snap, named, language, named).empty();
        }
        return at->second;
    };
    KnownWords known(snap, scan, {last});
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const auto& record = *snap.files()[file];
        if (record.is_config() || record.language() != language || !known.may_have_one(file)) {
            continue;
        }
        const FileText held(scan, record.path);
        const auto text = held.view();
        if (!has_word(text, last) || core::hash128(text) != record.content) {
            continue; // one that changed is told of by the scan for the whole name
        }
        analysis::parse::TimeLimit limit(kNamesTime);
        Lines lines(text);
        std::optional<NameSyntax> syntax;
        for (auto at = text.find(last); at != std::string_view::npos;
             at = text.find(last, at + 1)) {
            const auto end = at + last.size();
            auto next = end + 1;
            while (next < text.size() && name_byte(text[next])) {
                ++next;
            }
            if (!whole_word(text, at, end) || end >= text.size() || text[end] != dot ||
                !has(text.substr(end + 1, next - end - 1))) {
                continue;
            }
            const auto path = path_before(text, end, dot, whole.size() + 1);
            if (path == whole || !(dot + whole).ends_with(dot + std::string(path))) {
                continue; // the whole name, or a member of something: `door.Desk.Till`
            }
            if (!syntax) {
                syntax.emplace(snap.read_places(), record.path,
                               *snap.languages().find(record.language()), snap.languages(), text,
                               record.content, record.extracted->facts(), scan.stop,
                               record.extracted->prose());
            }
            const auto begin = static_cast<std::uint32_t>(at);
            const auto place = syntax->at(begin, static_cast<std::uint32_t>(end));
            if (place.kind != NamePlace::Kind::text && place.kind != NamePlace::Kind::quoted) {
                out.push_back({lines.use(file, begin, last.size()),
                               ModuleSpelling::How::unwritten,
                               std::string(last),
                               {}});
            }
        }
    }
    return out;
}

} // namespace ulsp::indexer
