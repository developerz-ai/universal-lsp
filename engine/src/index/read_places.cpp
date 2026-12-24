#include "engine/index/read_places.hpp"

#include "index/syntax_answers.hpp"
#include "index/syntax_text.hpp"

#include <iterator>
#include <utility>

namespace ulsp::indexer {
namespace {

/// A text's place among the kept: its key twice, the links and the counts.
constexpr std::size_t text_bytes = 256;

} // namespace

std::shared_ptr<SyntaxAnswers> ReadPlaces::answers(const analysis::parse::Language& language,
                                                   const core::Hash128& content) {
    std::shared_ptr<SyntaxAnswers> said;
    {
        const std::scoped_lock lock(mutex_);
        if (const auto at = where_.find(key_of(language, content)); at != where_.end()) {
            kept_.splice(kept_.begin(), kept_, at->second);
            return at->second->said;
        }
        said = std::make_shared<SyntaxAnswers>(cap_ / one_text);
    }
    weigh(language, content, said);
    return said;
}

void ReadPlaces::weigh(const analysis::parse::Language& language, const core::Hash128& content,
                       const std::shared_ptr<SyntaxAnswers>& said) {
    std::list<Kept> gone; // freed after the lock
    const std::scoped_lock lock(mutex_);
    const Key key = key_of(language, content);
    auto at = where_.find(key);
    if (at == where_.end()) {
        kept_.push_front({key, said, 0});
        at = where_.emplace(key, kept_.begin()).first;
    } else if (at->second->said != said) {
        return; // these had to go, and others were begun since
    }
    const std::size_t bytes = text_bytes + said->bytes();
    bytes_ += bytes - at->second->bytes;
    at->second->bytes = bytes;
    while (bytes_.load() > cap_) {
        bytes_ -= kept_.back().bytes;
        where_.erase(kept_.back().key);
        gone.splice(gone.begin(), kept_, std::prev(kept_.end()));
    }
}

std::shared_ptr<const SyntaxText>
ReadPlaces::parse(const analysis::parse::Language& language,
                  const analysis::parse::LanguageRegistry& languages, std::string_view text,
                  const core::Hash128& content, const std::stop_token& stop) {
    const Key key = key_of(language, content);
    std::shared_ptr<Parse> own;
    {
        std::unique_lock lock(mutex_);
        while (own == nullptr) {
            auto& at = parsing_[key];
            if (at == nullptr) {
                own = at = std::make_shared<Parse>();
                break;
            }
            const auto other = at;
            ++other->waiting;
            const bool done = parsed_.wait(lock, stop, [&] { return other->done; });
            auto shared = other->text.lock();
            if (--other->waiting == 0) {
                other->handed.reset();
            }
            if (!done) {
                break; // stopped: what follows reads nothing
            }
            if (shared != nullptr) {
                return shared;
            }
            if (const auto it = parsing_.find(key); it != parsing_.end() && it->second == other) {
                parsing_.erase(it);
            }
        }
    }
    std::shared_ptr<const SyntaxText> parsed;
    try {
        parsed = std::make_shared<const SyntaxText>(language, languages, text, stop);
    } catch (...) {
        if (own != nullptr) {
            finish(*own, nullptr);
        }
        throw;
    }
    if (own != nullptr) {
        parses_ += 1;
        finish(*own, parsed->whole() ? parsed : nullptr);
    }
    return parsed;
}

void ReadPlaces::finish(Parse& parse, const std::shared_ptr<const SyntaxText>& text) {
    {
        const std::scoped_lock lock(mutex_);
        parse.done = true;
        parse.text = text;
        parse.handed = parse.waiting == 0 ? nullptr : text;
        // Those nobody reads any more go here: what is left is what requests hold now.
        std::erase_if(parsing_, [&](const auto& each) {
            return each.second->done && each.second->text.expired();
        });
    }
    parsed_.notify_all();
}

std::size_t ReadPlaces::size() const {
    const std::scoped_lock lock(mutex_);
    return kept_.size();
}

} // namespace ulsp::indexer
