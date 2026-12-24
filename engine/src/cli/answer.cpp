#include "engine/cli/answer.hpp"

namespace ulsp::cli {

std::string envelope(rpc::MutDoc& doc, const Answer& answer, rpc::MutVal data) {
    const auto root = doc.object();
    doc.set(root, "status", doc.string(status_name(answer.exit)));
    doc.set(root, "summary", doc.string(answer.summary));
    doc.set(root, "data", data);
    const auto next = doc.array();
    for (const auto& command : answer.next) {
        doc.push(next, doc.string(command));
    }
    doc.set(root, "next", next);
    return doc.write(root) + "\n";
}

} // namespace ulsp::cli
