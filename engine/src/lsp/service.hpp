// What every LSP method handler shares for one session: the open documents,
// the workspace folders and their indexes, what the client said it supports,
// and the registration helpers that put the tier gate and the position
// boundary in front of every handler.
#ifndef ULSP_ENGINE_SRC_LSP_SERVICE_HPP
#define ULSP_ENGINE_SRC_LSP_SERVICE_HPP

#include "engine/lsp/index_backend.hpp"
#include "lsp/documents.hpp"
#include "lsp/folders.hpp"

#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

/// What the client's `initialize` capabilities allow.
struct ClientFeatures {
    bool snippets = false;
    bool markdown = true;
    bool hierarchical_symbols = true;
    /// It takes the edits of an answer with the version each document must have.
    bool document_changes = false;
    /// It renames a file where an answer says so (`resourceOperations`), among those edits: who
    /// says that takes them too, whatever it says of them.
    bool renames_files = false;
    /// It asks for diagnostics itself: none are pushed.
    bool pulls_diagnostics = false;
    /// The same, and it asks again when it is told to.
    bool refreshes_diagnostics = false;
};

/// The last semantic tokens sent per document, for `/delta`.
class TokenCache {
public:
    struct Entry {
        std::string result_id;
        std::vector<std::uint32_t> data;
    };

    /// Stores `data` for `uri` under a fresh result id and returns it.
    std::string store(const std::string& uri, std::vector<std::uint32_t> data);
    std::optional<Entry> get(const std::string& uri) const;
    void forget(const std::string& uri);

private:
    mutable std::mutex mutex_;
    std::map<std::string, Entry, std::less<>> entries_;
    std::uint64_t next_ = 0;
};

using DocumentHandler = std::function<rpc::MutVal(rpc::RequestContext&, const ViewPtr&)>;
using WorkspaceHandler = std::function<rpc::MutVal(rpc::RequestContext&)>;

class Service {
public:
    explicit Service(IndexBackendOptions options);

    const IndexBackendOptions& options() const noexcept { return options_; }

    Documents& documents() noexcept { return documents_; }

    Folders& folders() noexcept { return folders_; }

    TokenCache& tokens() noexcept { return tokens_; }

    ClientFeatures& client() noexcept { return client_; }

    void attach(LspServer& server) noexcept { server_ = &server; }

    LspServer& server() const;

    text::PositionEncoding encoding() const { return server().encoding(); }

    /// The tier of a document's language; nullopt for plain text.
    std::optional<Tier> tier(const analysis::parse::Language* language) const;

    /// Whether a method that takes `minimum` is answered for `language`.
    bool answers(const analysis::parse::Language* language, Tier minimum) const;

    /// Every official language, with its tier: what the server advertises
    /// before it knows a folder (an installed one is tiered per document).
    std::vector<LanguageTier> tiers() const;

    /// The languages of the folder holding `path` (its ulsp.lock's plugins
    /// too); the official ones outside every folder.
    Languages languages_of(const std::optional<std::filesystem::path>& path) const;

    /// Tells the user of each folder's problem (`window/showMessage`): an editor asks for no
    /// `ulsp/status`. Once, and again when it is another one or comes back.
    void show_problems();

    /// The client's URI for an indexed file: the open document's spelling
    /// when it is open, else built from the path.
    std::string uri_for(const Folder& folder, std::string_view relative) const;

    /// Throws while a document of one of `folders` was lost: it may have what is asked about.
    void refuse_lost(const std::vector<FolderPtr>& folders) const;

    /// `textDocument/<x>`: on the document's lane, past the tier gate (a
    /// document `answers` refuses `minimum` for gets null; nullopt: every one is
    /// answered, plain text too). Which text of the other open documents it sees:
    /// lsp/method_reads.hpp, for both.
    void add_document_request(rpc::Dispatcher& dispatcher, const std::string& method,
                              std::optional<Tier> minimum, DocumentHandler handler);
    void add_workspace_request(rpc::Dispatcher& dispatcher, const std::string& method,
                               WorkspaceHandler handler);

private:
    /// What every request does first.
    void begin(const std::string& method, const rpc::RequestContext& context);

    /// The folders the answer of a workspace request is of: that of the item, the document or the
    /// folder it names, else all of them, but for `ulsp/impact`: it answers from the first then.
    std::vector<FolderPtr> asked_of(std::string_view method, const rpc::JsonValue& params) const;

    /// What a request is about, as far as its document says.
    enum class Subject : std::uint8_t {
        no_name, // nothing is at its position
        a_local, // that no other file can name
        a_name,  // of the workspace, or it takes no position
    };

    /// What stands at `offset`. Not a local: a parameter, which a call may name (`f(x=1)`).
    static Subject subject_at(const ViewPtr& view, std::uint32_t offset,
                              const std::stop_token& stop);

    /// The answer of `handler`, or an error in place of one that `folders`, whose index it is
    /// from, are not complete enough for (Claims, lsp/method_reads.hpp).
    rpc::MutVal within_claims(const std::string& method, rpc::RequestContext& context,
                              const std::vector<FolderPtr>& folders,
                              const std::function<Subject()>& subject,
                              const WorkspaceHandler& handler) const;

    IndexBackendOptions options_;
    /// What every folder's languages extend (session::languages).
    Languages official_;
    Documents documents_;
    Folders folders_;
    TokenCache tokens_;
    ClientFeatures client_;
    LspServer* server_ = nullptr;
    std::mutex shown_mutex_;
    std::map<std::string, std::string> shown_; // folder URI -> the problem last shown
};

/// The `position` param of a document request, as a byte offset of `view`.
std::uint32_t request_offset(const rpc::RequestContext& context, const DocView& view,
                             text::PositionEncoding encoding);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_SERVICE_HPP
