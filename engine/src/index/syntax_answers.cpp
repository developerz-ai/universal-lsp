#include "index/syntax_answers.hpp"

#include <functional>

namespace ulsp::indexer {
namespace {

/// The view an answer has of the text; null for one that has none.
std::string_view* view_in(SyntaxAnswers::Answer& answer) {
    if (auto* place = std::get_if<NamePlace>(&answer)) {
        return &place->receiver;
    }
    auto* attribute = std::get_if<SyntaxAttribute>(&answer);
    return attribute == nullptr ? nullptr : &attribute->name;
}

bool part_of(std::string_view text, std::string_view part) {
    const std::less_equal<const char*> le;
    return !part.empty() && le(text.data(), part.data()) &&
           le(part.data() + part.size(), text.data() + text.size());
}

/// A node of the map: its links and colour.
constexpr std::size_t node_bytes = 4 * sizeof(void*);

} // namespace

std::optional<SyntaxAnswers::Answer> SyntaxAnswers::find(const Question& question,
                                                         std::string_view text) const {
    const std::scoped_lock lock(mutex_);
    const auto it = said_.find(question);
    if (it == said_.end()) {
        return std::nullopt;
    }
    Answer answer = it->second.answer;
    const auto at = it->second.at;
    if (auto* view = view_in(answer); view != nullptr && at) {
        *view = text.substr(*at, view->size());
    }
    return answer;
}

void SyntaxAnswers::add(Question question, Answer answer, std::string_view text) {
    std::optional<std::uint32_t> at;
    if (const auto* view = view_in(answer); view != nullptr && part_of(text, *view)) {
        at = static_cast<std::uint32_t>(view->data() - text.data());
    }
    const auto* exported = std::get_if<std::optional<std::string>>(&answer);
    const std::size_t bytes = node_bytes + sizeof(Question) + sizeof(Said) + question.name.size() +
                              (exported != nullptr && *exported ? (*exported)->size() : 0);
    const std::scoped_lock lock(mutex_);
    too_many_ = too_many_ || bytes_.load() + bytes > most_;
    if (too_many_) {
        said_.clear();
        bytes_ = 0;
    } else if (said_.try_emplace(std::move(question), Said{std::move(answer), at}).second) {
        bytes_ += bytes;
    }
}

bool SyntaxAnswers::knows(std::uint32_t begin) const {
    using Kind = Question::Kind;
    const std::scoped_lock lock(mutex_);
    for (const auto kind : {Kind::place, Kind::node, Kind::attribute}) {
        const auto it = said_.lower_bound(Question{.kind = kind, .begin = begin});
        if (it != said_.end() && it->first.kind == kind && it->first.begin == begin) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::indexer
