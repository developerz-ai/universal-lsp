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

std::shared_ptr<SyntaxAnswers> ReadPlaces::answers(std::string_view path,
                                                   const analysis::parse::Language& language,
                                                   const core::Hash128& content) {
    std::list<Kept> gone; // freed after the lock
    const std::scoped_lock lock(mutex_);
    const Key key = key_of(language, content);
    if (const auto at = where_.find(key); at != where_.end()) {
        kept_.splice(kept_.begin(), kept_, at->second);
        return at->second->said;
    }
    auto said = std::make_shared<SyntaxAnswers>(cap_ / one_text);
    kept_.push_front({key, std::string(path), said, 0});
    where_.emplace(key, kept_.begin());
    count(kept_.front(), gone);
    return said;
}

std::shared_ptr<const SyntaxAnswers> ReadPlaces::known(const analysis::parse::Language& language,
                                                       const core::Hash128& content) const {
    const std::scoped_lock lock(mutex_);
    const auto at = where_.find(key_of(language, content));
    return at == where_.end() ? nullptr : at->second->said;
}

void ReadPlaces::weigh(const analysis::parse::Language& language, const core::Hash128& content,
                       const std::shared_ptr<SyntaxAnswers>& said) {
    std::list<Kept> gone; // freed after the lock
    const std::scoped_lock lock(mutex_);
    if (const auto at = where_.find(key_of(language, content));
        at != where_.end() && at->second->said == said) {
        count(*at->second, gone);
    }
}

void ReadPlaces::keep(const std::function<bool(std::string_view, const core::Hash128&)>& indexed) {
    std::list<Kept> gone; // freed after the lock
    const std::scoped_lock lock(mutex_);
    for (auto at = kept_.begin(); at != kept_.end();) {
        const auto kept = at++;
        const core::Hash128 content{.low = std::get<0>(kept->key), .high = std::get<1>(kept->key)};
        if (!indexed(kept->path, content)) {
            drop(kept, gone);
        }
    }
}

void ReadPlaces::count(Kept& kept, std::list<Kept>& gone) {
    const std::size_t bytes = text_bytes + kept.path.size() + kept.said->bytes();
    bytes_ += bytes - kept.bytes;
    kept.bytes = bytes;
    while (bytes_.load() > cap_) {
        drop(std::prev(kept_.end()), gone);
    }
}

void ReadPlaces::drop(std::list<Kept>::iterator kept, std::list<Kept>& gone) {
    bytes_ -= kept->bytes;
    where_.erase(kept->key);
    gone.splice(gone.begin(), kept_, kept);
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
