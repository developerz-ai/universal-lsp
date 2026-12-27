// What is asked of a file's syntax: known from an earlier question (engine/index/read_places.hpp),
// or read from its tree (index/name_syntax.cpp) and known from then on.
#include "analysis/parse/time_limit.hpp"
#include "index/name_syntax.hpp"

#include <algorithm>
#include <utility>
#include <variant>

namespace ulsp::indexer {

NameSyntax::NameSyntax(ReadPlaces& places, std::string_view path,
                       const analysis::parse::Language& language,
                       const analysis::parse::LanguageRegistry& languages, std::string_view text,
                       const core::Hash128& content, const analysis::extract::FileFacts& facts,
                       std::stop_token stop)
    : places_(places), language_(language), languages_(languages), text_(text), content_(content),
      facts_(facts), stop_(std::move(stop)), answers_(places_.answers(path, language, content)) {}

const SyntaxText& NameSyntax::parsed() {
    if (text_read_ == nullptr) {
        text_read_ = places_.parse(language_, languages_, text_, content_, stop_);
    }
    return *text_read_;
}

template <class Read>
auto NameSyntax::said(const Question& question, const Read& read) -> decltype(read()) {
    using Said = decltype(read());
    if (auto known = answers_->find(question, text_)) {
        return std::get<Said>(std::move(*known));
    }
    Said now = read();
    // Read half way, a text says less than it holds.
    if (parsed().whole() && !stop_.stop_requested() && !analysis::parse::TimeLimit::reached()) {
        answers_->add(question, now, text_);
        places_.weigh(language_, content_, answers_);
    }
    return now;
}

NamePlace NameSyntax::at(std::uint32_t begin, std::uint32_t end) {
    return said({Question::Kind::place, begin, end}, [&] { return read_place(begin, end); });
}

SyntaxNode NameSyntax::node(std::uint32_t begin, std::uint32_t end) {
    return said({Question::Kind::node, begin, end}, [&] { return read_node(begin, end); });
}

SyntaxAttribute NameSyntax::attribute(std::uint32_t at) {
    return said({Question::Kind::attribute, at, at}, [&] { return read_attribute(at); });
}

std::optional<SyntaxScope> NameSyntax::scope_of(std::uint32_t begin, std::uint32_t end) {
    return said({Question::Kind::scope, begin, end}, [&] { return read_scope(begin, end); });
}

std::optional<std::string> NameSyntax::exported_as(std::uint32_t begin, std::uint32_t end) {
    return said({Question::Kind::exported, begin, end}, [&] { return read_export(begin, end); });
}

bool NameSyntax::declares(std::string_view name) {
    return said({Question::Kind::declares, 0, 0, std::string(name)}, [&] {
        return std::ranges::any_of(parsed().trees(stop_), [&](const Tree* tree) {
            const auto* index = tree->tree ? locals(*tree) : nullptr;
            return index != nullptr &&
                   std::ranges::any_of(index->definitions(),
                                       [&](const auto& d) { return d.name == name; });
        });
    });
}

} // namespace ulsp::indexer
