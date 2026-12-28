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
                       std::stop_token stop, analysis::extract::ProseMap prose, ReadAhead* ahead)
    : places_(places), language_(language), languages_(languages), text_(text), content_(content),
      facts_(facts), stop_(std::move(stop)), prose_(std::move(prose)), ahead_(ahead) {
    if (ahead_ != nullptr && !ahead_->done) {
        known_ = places_.known(language, content);
    } else {
        answers_ = places_.answers(path, language, content);
        known_ = answers_;
    }
}

const SyntaxText& NameSyntax::parsed() {
    if (text_read_ == nullptr) {
        text_read_ = places_.parse(language_, languages_, text_, content_, stop_);
    }
    return *text_read_;
}

template <class Read>
auto NameSyntax::said(const Question& question, const Read& read) -> decltype(read()) {
    using Said = decltype(read());
    if (auto known = known_ ? known_->find(question, text_) : std::nullopt) {
        return std::get<Said>(std::move(*known));
    }
    auto read_ahead = ahead_ != nullptr ? ahead_->answers.find(question, text_) : std::nullopt;
    if (read_ahead && answers_ == nullptr) {
        return std::get<Said>(std::move(*read_ahead));
    }
    Said now = read_ahead ? std::get<Said>(std::move(*read_ahead)) : read();
    // Read half way, a text says less than it holds; one that was not read said it by the index.
    if ((text_read_ == nullptr || text_read_->whole()) && !stop_.stop_requested() &&
        !analysis::parse::TimeLimit::reached()) {
        if (answers_ == nullptr) {
            ahead_->answers.add(question, now, text_);
        } else {
            answers_->add(question, now, text_);
            places_.weigh(language_, content_, answers_);
        }
    }
    return now;
}

NamePlace NameSyntax::at(std::uint32_t begin, std::uint32_t end) {
    return said({Question::Kind::place, begin, end}, [&] {
        const auto by_index = told(begin, end);
        return by_index ? *by_index : read_place(begin, end);
    });
}

bool NameSyntax::of_words(std::uint32_t begin, std::uint32_t end) const {
    return prose_.known() && begin < end && name_byte(text_[begin]) && name_byte(text_[end - 1]);
}

bool NameSyntax::lists_names() {
    if (!lists_names_) {
        lists_names_ =
            language_.id() == "python" && text_.find("__all__") != std::string_view::npos;
    }
    return lists_names_.value_or(false);
}

std::optional<NamePlace> NameSyntax::told(std::uint32_t begin, std::uint32_t end) {
    using analysis::extract::ProseKind;
    if (!of_words(begin, end)) {
        return std::nullopt;
    }
    NamePlace place;
    place.language = &language_;
    const auto kind = prose_.at(begin, end);
    if (!kind) {
        // `$run`, a parameter or a variable. Not `self::$run`, nor where the grammar lost its way.
        const bool variable = language_.id() == "php" && !facts_.syntax_errors && begin > 0 &&
                              text_[begin - 1] == '$' &&
                              !behind_an_accessor(text_, begin - 1, language_.rules().receivers);
        place.kind = NamePlace::Kind::local;
        return variable ? std::optional(place) : std::nullopt;
    }
    // What a string may be read for, only the tree tells (read_by_a_string, runs_name).
    const auto name = text_.substr(begin, end - begin);
    const bool may_be_read = *kind == ProseKind::string && analysis::extract::is_joined(name);
    if (*kind == ProseKind::page || may_be_read || lists_names()) {
        return std::nullopt;
    }
    place.kind = analysis::extract::names_it(text_, begin, name.size()) ? NamePlace::Kind::quoted
                                                                        : NamePlace::Kind::text;
    return place;
}

bool NameSyntax::in_page(std::uint32_t begin, std::uint32_t end) {
    return of_words(begin, end) ? prose_.at(begin, end) == analysis::extract::ProseKind::page
                                : node(begin, end).type == "text";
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
