/**
 * The lines that release something by hand and are right to: the inside of an owner,
 * the C ABI's destroy functions, and a close whose result is the answer. Pinned by the
 * whole line, one entry a line, so a second release in the same file is still a finding.
 */
export interface Allowed {
  file: string;
  /** The line, trimmed. An identical one needs an entry, and a reason, of its own. */
  code: string;
  reason: string;
}

export const ALLOWLIST: Allowed[] = [
  {
    file: 'engine/src/watch/marker_dir.cpp',
    code: 'const std::unique_ptr<std::remove_pointer_t<acl_t>, decltype([](acl_t a) { ::acl_free(a); })>',
    reason: 'The unique_ptr deleter that owns a macOS ACL.',
  },
  {
    file: 'engine/src/core/owned_dir_posix.cpp',
    code: 'const std::unique_ptr<std::remove_pointer_t<acl_t>, decltype([](acl_t a) { ::acl_free(a); })>',
    reason: 'The unique_ptr deleter that owns the macOS ACL OwnedDir::open checks.',
  },
  {
    file: 'engine/src/crash/handler_posix.cpp',
    code: 'const std::unique_ptr<std::remove_pointer_t<acl_t>, decltype([](acl_t a) { ::acl_free(a); })>',
    reason: 'The unique_ptr deleter that owns the empty ACL a crash file is given on macOS.',
  },
  {
    file: 'analysis/include/analysis/parse/ts_handles.hpp',
    code: '~TreeCursor() { ts_tree_cursor_delete(&cursor_); }',
    reason: 'TreeCursor is the wrapper for TSTreeCursor.',
  },
  {
    file: 'engine/src/crash/handler_posix.cpp',
    code: '::close(STDIN_FILENO);',
    reason: 'A crash out of descriptors: the dying process frees two for its crash file.',
  },
  {
    file: 'engine/src/crash/handler_posix.cpp',
    code: '::close(STDOUT_FILENO);',
    reason: 'The second one.',
  },
  {
    file: 'engine/src/crash/handler_posix.cpp',
    code: '::munmap(stack_, signal_stack_bytes);',
    reason: "ThreadScope's destructor: it owns the thread's signal stack.",
  },
  {
    file: 'engine/src/cache/sweep.cpp',
    code: '::CloseHandle(handle);',
    reason: "SweepGate's deleter: the region lock is dropped before the handle.",
  },
  {
    file: 'engine/src/cache/ulix.cpp',
    code: '::close(fd_);',
    reason: "AtomicWriter's destructor: it owns the descriptor until commit().",
  },
  {
    file: 'engine/src/cache/ulix.cpp',
    code: 'std::fclose(file_);',
    reason: 'The same destructor on Windows.',
  },
  {
    file: 'engine/src/cache/ulix.cpp',
    code: 'if (::close(std::exchange(fd_, -1)) != 0) {',
    reason: 'commit() must see a failed close: a network filesystem reports a lost write there.',
  },
  {
    file: 'engine/src/cache/ulix.cpp',
    code: 'if (std::fclose(std::exchange(file_, nullptr)) != 0) {',
    reason: 'The same checked close on Windows.',
  },
  {
    file: 'engine/src/core/handles.cpp',
    code: '::CloseHandle(handle);',
    reason: "The deleter behind core's HANDLE owner.",
  },
  {
    file: 'engine/src/core/handles.cpp',
    code: '::LocalFree(memory);',
    reason: "The deleter behind core's LocalAlloc owner.",
  },
  {
    file: 'engine/src/core/handles.cpp',
    code: '::FindClose(handle);',
    reason: "The deleter behind core's FindFirstFileExW search-handle owner.",
  },
  {
    file: 'engine/src/core/handles.cpp',
    code: '(void)::close(fd_);',
    reason: "UniqueFd's release.",
  },
  {
    file: 'engine/src/core/handles.cpp',
    code: 'return ::close(release()) == 0;',
    reason:
      "UniqueFd's checked close: a network filesystem reports a lost write there, so a writer must see it fail.",
  },
  {
    file: 'engine/src/core/mapped_file.cpp',
    code: 'UnmapViewOfFile(mapping_);',
    reason: 'MappedFile owns its view: unmap() runs from the destructor and the move.',
  },
  {
    file: 'engine/src/core/mapped_file.cpp',
    code: '(void)::munmap(mapping_, mapped_size_);',
    reason: 'The same on POSIX; the size travels with the address, so no plain deleter fits.',
  },
  {
    file: 'engine/src/daemon/socket_activation.cpp',
    code: 'std::free(fds);',
    reason: "launchd's array, freed after the one read of it; nothing between can throw.",
  },
  {
    file: 'engine/src/daemon/socket_posix.cpp',
    code: '::close(handle_);',
    reason: "OwnedHandle's destructor.",
  },
  {
    file: 'engine/src/daemon/socket_win.cpp',
    code: '::CloseHandle(handle);',
    reason: "close_native: what this file's handle owners call.",
  },
  {
    file: 'engine/src/export/sqlite_export.cpp',
    code: 'void operator()(sqlite3* db) const noexcept { sqlite3_close(db); }',
    reason: 'The unique_ptr deleter for a connection.',
  },
  {
    file: 'engine/src/export/sqlite_export.cpp',
    code: 'void operator()(sqlite3_stmt* s) const noexcept { sqlite3_finalize(s); }',
    reason: 'The unique_ptr deleter for a statement.',
  },
  {
    file: 'engine/src/export/sqlite_export.cpp',
    code: 'if (sqlite3_close(db_.release()) != SQLITE_OK) {',
    reason: 'The export must see a failed close; a destructor cannot report it.',
  },
  {
    file: 'engine/src/index/trace_path_win.hpp',
    code: 'return search != INVALID_HANDLE_VALUE && ::FindClose(search) != 0;',
    reason: 'Closed in the expression that tests it, and its result is part of the answer.',
  },
  {
    file: 'engine/src/plugin/budget.cpp',
    code: 'std::free(block);',
    reason: "Lua's allocator callback: Lua owns the block and asks for it to be freed.",
  },
  {
    file: 'engine/src/plugin/lua_state.cpp',
    code: 'lua_close(state);',
    reason: 'close_lua, the deleter of the lua_State owner.',
  },
  {
    file: 'engine/src/update/socket.cpp',
    code: '::closesocket(native(handle));',
    reason: "close_native: what Socket's destructor calls on Windows.",
  },
  {
    file: 'engine/src/update/socket.cpp',
    code: '::close(native(handle));',
    reason: 'The same on POSIX.',
  },
  {
    file: 'engine/src/update/socket.cpp',
    code: 'void operator()(addrinfo* list) const noexcept { ::freeaddrinfo(list); }',
    reason: 'The unique_ptr deleter for a getaddrinfo list.',
  },
  {
    file: 'engine/src/workspace/dir_reader_win.cpp',
    code: 'FindClose(find);',
    reason: "DirReader::State's destructor.",
  },
  {
    file: 'graph-lite/src/batch.cpp',
    code: 'delete b;',
    reason: "The C ABI's destroy: the embedder owns the object through a raw pointer.",
  },
  {
    file: 'graph-lite/src/cursor.cpp',
    code: 'delete c;',
    reason: "The C ABI's destroy for a cursor.",
  },
  {
    file: 'graph-lite/src/filter.cpp',
    code: 'delete filter;',
    reason: "The C ABI's destroy for a filter.",
  },
  {
    file: 'graph-lite/src/model.cpp',
    code: 'delete g;',
    reason: "The C ABI's destroy for a writable graph.",
  },
  {
    file: 'graph-lite/src/traversal.cpp',
    code: 'delete traversal;',
    reason: "The C ABI's destroy for a traversal.",
  },
  {
    file: 'graph-lite/src/coordination.cpp',
    code: 'delete snapshot;',
    reason: 'The last reference of a snapshot that C callers count.',
  },
  {
    file: 'graph-lite/src/mapped_file.cpp',
    code: 'UnmapViewOfFile(data_);',
    reason: 'MappedFile::release: the view must go before the mapping and the file.',
  },
  {
    file: 'graph-lite/src/mapped_file.cpp',
    code: '::munmap(const_cast<unsigned char*>(data_), static_cast<size_t>(size_));',
    reason: 'The same on POSIX; the size travels with the address.',
  },
  {
    file: 'graph-lite/src/owned.hpp',
    code: 'static void release(Handle handle) noexcept { CloseHandle(handle); }',
    reason: "Owned's traits for a file HANDLE.",
  },
  {
    file: 'graph-lite/src/owned.hpp',
    code: 'static void release(Handle handle) noexcept { CloseHandle(handle); }',
    reason: "Owned's traits for a kernel-object HANDLE.",
  },
  {
    file: 'graph-lite/src/owned.hpp',
    code: 'static void release(Handle block) noexcept { LocalFree(block); }',
    reason: "Owned's traits for a LocalAlloc block.",
  },
  {
    file: 'graph-lite/src/owned.hpp',
    code: 'static void release(Handle fd) noexcept { ::close(fd); }',
    reason: "Owned's traits for a descriptor.",
  },
  {
    file: 'graph-lite/src/owned.hpp',
    code: 'static void release(Handle acl) noexcept { ::acl_free(acl); }',
    reason: "Owned's traits for a macOS ACL.",
  },
  {
    file: 'graph-lite/src/persistence_replace.cpp',
    code: '[[nodiscard]] int close_file() noexcept { return ::close(file_.release()) == 0 ? 0 : errno; }',
    reason: 'A save must see a failed close: a write may fail as late as there.',
  },
  {
    file: 'engine/src/core/stdio.cpp',
    code: '(void)std::fclose(file);',
    reason: "read_file's deleter; the file was only read, so closing it has nothing to report.",
  },
];
