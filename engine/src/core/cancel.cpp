#include "engine/core/cancel.hpp"

namespace ulsp::core {

FileGenerations::Entry& FileGenerations::entry(FileId file) {
    return entries_.try_emplace(file).first->second;
}

JobTicket FileGenerations::begin(FileId file) {
    const std::scoped_lock lock(mutex_);
    Entry& e = entry(file);
    return {file, e.generation, e.stop.get_token()};
}

Generation FileGenerations::supersede(FileId file) {
    const std::scoped_lock lock(mutex_);
    Entry& e = entry(file);
    e.stop.request_stop();
    e.stop = std::stop_source{};
    e.generation = Generation{e.generation.value() + 1};
    return e.generation;
}

Generation FileGenerations::current(FileId file) const {
    const std::scoped_lock lock(mutex_);
    const auto it = entries_.find(file);
    return it == entries_.end() ? Generation{} : it->second.generation;
}

bool FileGenerations::is_current(const JobTicket& ticket) const {
    return current(ticket.file) == ticket.generation;
}

} // namespace ulsp::core
