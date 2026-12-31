// textDocument/diagnostic: the diagnostics of a document for a client that asks for them itself.
// It has them of the text it sent last, with no wait for a debounce, and may cancel. The id of a
// report is a hash of what it says: the client that has it is told so in place of the same list,
// and the server keeps nothing for that.
#include "engine/core/hash.hpp"
#include "lsp/diagnostics.hpp"

#include <algorithm>
#include <exception>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

rpc::MutVal report(rpc::RequestContext& context, rpc::MutVal items) {
    rpc::MutDoc& out = context.out();
    const auto hash = core::hash128(out.write(items));
    const std::string id = std::to_string(hash.high) + "." + std::to_string(hash.low);
    const rpc::JsonValue previous = context.params().field("previousResultId");
    const bool known = previous.is_string() && previous.as_string() == id;
    rpc::MutVal result = out.object();
    out.set(result, "kind", out.string(known ? "unchanged" : "full"));
    out.set(result, "resultId", out.string(id));
    if (!known) {
        out.set(result, "items", items);
    }
    return result;
}

/// `view` for who has to know which document it is, and no more: a client may ask of every file.
ViewPtr without_text(const DocView& view) {
    return std::make_shared<const DocView>(view.uri(), view.path(), nullptr, view.client_version(),
                                           std::string(), analysis::parse::TreeHandle{},
                                           view.languages());
}

} // namespace

void attempt(const Service& service, const DocView& view, const std::stop_token& stop,
             const std::function<void()>& work) {
    try {
        work();
    } catch (const std::exception& e) {
        core::Logger* log = service.options().workspaces->registry().options().host.log;
        if (log != nullptr && !stop.stop_requested()) {
            log->log(core::LogLevel::error, "diagnostics of " + view.uri() + ": " + e.what(), {},
                     core::where_made(e));
        }
    }
}

FromIndex from_index(Service& service, const DocView& view, const std::stop_token& stop) {
    const auto& path = view.path();
    const auto hit = path ? service.folders().locate(*path) : std::nullopt;
    if (!hit) {
        return {};
    }
    const auto snap = hit->folder->snapshot_unasked(stop);
    if (snap == nullptr) {
        return {.found = {}, .whole = false};
    }
    // Also of one that is not complete: what it has proven is said, and once it is whole the
    // document is looked at again, for more and for less. Else each large change on the disk would
    // take the warnings away for as long as it is read.
    return {layer_diagnostics(view, *snap, hit->folder->root, hit->relative),
            snap->status().whole()};
}

void advertise_diagnostics(rpc::MutDoc& out, rpc::MutVal capabilities) {
    rpc::MutVal provider = out.object();
    out.set(provider, "interFileDependencies", out.boolean(true)); // the layers
    out.set(provider, "workspaceDiagnostics", out.boolean(false));
    out.set(capabilities, "diagnosticProvider", provider);
}

void register_diagnostics(Service& service, rpc::Dispatcher& dispatcher,
                          DiagnosticsPublisher& publisher) {
    service.add_document_request(
        dispatcher, "textDocument/diagnostic", std::nullopt,
        [&service, &publisher](rpc::RequestContext& context, const ViewPtr& view) {
            const auto& stop = context.stop();
            const auto seen = publisher.events();
            FromIndex index;
            attempt(service, *view, stop, [&] { index = from_index(service, *view, stop); });
            std::vector<IndexDiagnostic> extra = index.found;
            attempt(service, *view, stop, [&] {
                std::ranges::move(type_diagnostics(*view, stop), std::back_inserter(extra));
            });
            context.throw_if_cancelled();
            if (service.client().refreshes_diagnostics) {
                const auto open = service.documents().find(view->uri());
                if (open == view) {
                    publisher.told(view, std::move(index.found), seen);
                } else if (open == nullptr && !view->client_version() && !index.whole) {
                    // A file that it did not open: looked at once more, as it is by then.
                    publisher.told(without_text(*view), std::move(index.found), seen);
                }
            }
            return report(context,
                          diagnostic_items(context.out(), *view, service.encoding(), extra));
        });
}

} // namespace ulsp::lsp::detail
