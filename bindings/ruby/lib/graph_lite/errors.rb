# frozen_string_literal: true

module GraphLite
  STATUS = {
    ok: 0, invalid_argument: 1, out_of_memory: 2, not_found: 3, io: 4, corrupt: 5,
    version_mismatch: 6, buffer_too_small: 7, end: 8, no_path: 9, unsupported: 10, read_only: 11
  }.freeze

  # The shared library is missing, or does not export the bound ABI.
  class LibraryLoadError < StandardError; end

  # A handle was used after #close.
  class ClosedError < StandardError; end

  # A graph-lite call returned a non-OK status.
  #
  # `status` is the raw integer code. `offset` is the byte offset a save or load
  # failed at, `batch_index` the zero-based operation a batch apply refused; both
  # are nil when the call reports neither.
  class Error < StandardError
    attr_reader :status, :operation, :offset, :batch_index

    def initialize(status, operation, text, offset: nil, batch_index: nil)
      @status = status
      @operation = operation
      @offset = offset
      @batch_index = batch_index
      detail = +""
      detail << ", at byte offset #{offset}" if offset
      detail << ", at batch operation #{batch_index}" if batch_index
      super("#{operation}: #{text} (status #{status}#{detail})")
    end

    # The status as a symbol from STATUS, or nil for a code this binding predates.
    def status_name = STATUS.key(status)
  end

  class InvalidArgumentError < Error; end
  class OutOfMemoryError < Error; end
  class NotFoundError < Error; end
  class IoError < Error; end
  class CorruptError < Error; end
  class VersionMismatchError < Error; end
  class BufferTooSmallError < Error; end
  class NoPathError < Error; end
  class UnsupportedError < Error; end
  class ReadOnlyError < Error; end

  ERRORS = {
    1 => InvalidArgumentError, 2 => OutOfMemoryError, 3 => NotFoundError, 4 => IoError,
    5 => CorruptError, 6 => VersionMismatchError, 7 => BufferTooSmallError, 9 => NoPathError,
    10 => UnsupportedError, 11 => ReadOnlyError
  }.freeze

  # Raises the exception for `status` unless it is OK.
  def self.check(status, operation, **detail)
    return if status.zero?

    text = ABI.call(:graph_lite_status_string, status)
    raise ERRORS.fetch(status, Error).new(status, operation, text, **detail)
  end

  # Calls one status-returning entry point and raises on failure.
  def self.call!(name, *arguments, **detail)
    check(ABI.call(name, *arguments), name.to_s, **detail)
  end
end
