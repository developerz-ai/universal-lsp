# frozen_string_literal: true

require "fiddle"

module GraphLite
  # The graph-lite C ABI as Fiddle sees it: one table, bound eagerly at load.
  #
  # SIGNATURES is checked against graph-lite.h by
  # tests/graph-lite/bindings/abi_coverage.test.ts -- every exported entry point
  # must be here with the same parameter widths, and nothing stale may remain.
  module ABI
    LIBRARY_ENV = "GRAPH_LITE_LIBRARY"
    UINT32_MAX = (2**32) - 1
    UINT64_MAX = (2**64) - 1

    VOID = Fiddle::TYPE_VOID
    PTR = Fiddle::TYPE_VOIDP
    STR = Fiddle::TYPE_CONST_STRING
    I32 = Fiddle::TYPE_INT
    U16 = Fiddle::TYPE_UINT16_T
    U32 = Fiddle::TYPE_UINT32_T
    U64 = Fiddle::TYPE_UINT64_T
    I64 = Fiddle::TYPE_INT64_T
    F64 = Fiddle::TYPE_DOUBLE
    USIZE = Fiddle::TYPE_SIZE_T

    # Fiddle wraps an out-of-range Integer silently; these bounds refuse it.
    RANGES = {
      I32 => (-(2**31)..(2**31) - 1),
      U32 => (0..UINT32_MAX),
      U64 => (0..UINT64_MAX),
      I64 => (-(2**63)..(2**63) - 1),
      USIZE => (0..(2**(8 * Fiddle::SIZEOF_SIZE_T)) - 1)
    }.freeze

    SIGNATURES = {
      graph_lite_pagerank: [I32, [PTR, PTR, F64, U32, F64, PTR, U64, PTR, PTR, U64, PTR]],
      graph_lite_scc: [I32, [PTR, PTR, PTR, PTR, U64, PTR, PTR]],
      graph_lite_wcc: [I32, [PTR, PTR, PTR, PTR, U64, PTR, PTR]],
      graph_lite_label_propagation: [I32, [PTR, PTR, U32, PTR, PTR, U64, PTR, PTR]],
      graph_lite_k_hop_count: [I32, [PTR, PTR, I32, PTR, U64, U32, PTR]],
      graph_lite_snapshot: [I32, [PTR, PTR]],
      graph_lite_reserve_node_ids: [I32, [PTR, U64, PTR]],
      graph_lite_reserve_edge_ids: [I32, [PTR, U64, PTR]],
      graph_lite_batch_create: [I32, [PTR]],
      graph_lite_batch_destroy: [VOID, [PTR]],
      graph_lite_batch_size: [U64, [PTR]],
      graph_lite_batch_add_node: [I32, [PTR, U64, U64]],
      graph_lite_batch_add_edge: [I32, [PTR, U64, U64, U64, U64]],
      graph_lite_batch_remove_node: [I32, [PTR, U64]],
      graph_lite_batch_remove_edge: [I32, [PTR, U64]],
      graph_lite_batch_set_int: [I32, [PTR, I32, U64, STR, I64]],
      graph_lite_batch_set_double: [I32, [PTR, I32, U64, STR, F64]],
      graph_lite_batch_set_bool: [I32, [PTR, I32, U64, STR, I32]],
      graph_lite_batch_set_string: [I32, [PTR, I32, U64, STR, STR]],
      graph_lite_batch_apply: [I32, [PTR, PTR, PTR]],
      graph_lite_compaction_debt: [I32, [PTR, PTR]],
      graph_lite_compact: [I32, [PTR]],
      graph_lite_version: [VOID, [PTR, PTR, PTR]],
      graph_lite_check_version: [I32, [I32, I32, I32]],
      graph_lite_version_string: [STR, []],
      graph_lite_status_string: [STR, [I32]],
      graph_lite_graph_create: [I32, [PTR]],
      graph_lite_graph_destroy: [VOID, [PTR]],
      graph_lite_add_node: [I32, [PTR, U64, PTR]],
      graph_lite_remove_node: [I32, [PTR, U64]],
      graph_lite_node_tag: [I32, [PTR, U64, PTR]],
      graph_lite_add_edge: [I32, [PTR, U64, U64, U64, PTR]],
      graph_lite_remove_edge: [I32, [PTR, U64]],
      graph_lite_edge_info: [I32, [PTR, U64, PTR, PTR, PTR]],
      graph_lite_node_count: [USIZE, [PTR]],
      graph_lite_edge_count: [USIZE, [PTR]],
      graph_lite_out_edges: [I32, [PTR, U64, PTR, USIZE, PTR]],
      graph_lite_in_edges: [I32, [PTR, U64, PTR, USIZE, PTR]],
      graph_lite_node_out_degree: [I32, [PTR, U64, PTR]],
      graph_lite_node_in_degree: [I32, [PTR, U64, PTR]],
      graph_lite_node_out_neighbors: [I32, [PTR, U64, PTR, U64, PTR]],
      graph_lite_node_in_neighbors: [I32, [PTR, U64, PTR, U64, PTR]],
      graph_lite_graph_memory_usage: [I32, [PTR, PTR]],
      graph_lite_format_version: [U16, []],
      graph_lite_save: [I32, [PTR, STR, PTR]],
      graph_lite_load: [I32, [STR, PTR, PTR]],
      graph_lite_set_int: [I32, [PTR, I32, U64, STR, I64]],
      graph_lite_set_double: [I32, [PTR, I32, U64, STR, F64]],
      graph_lite_set_bool: [I32, [PTR, I32, U64, STR, I32]],
      graph_lite_set_string: [I32, [PTR, I32, U64, STR, STR]],
      graph_lite_property_kind: [I32, [PTR, I32, U64, STR, PTR]],
      graph_lite_get_int: [I32, [PTR, I32, U64, STR, PTR]],
      graph_lite_get_double: [I32, [PTR, I32, U64, STR, PTR]],
      graph_lite_get_bool: [I32, [PTR, I32, U64, STR, PTR]],
      graph_lite_get_string: [I32, [PTR, I32, U64, STR, PTR, USIZE, PTR]],
      graph_lite_remove_property: [I32, [PTR, I32, U64, STR]],
      graph_lite_cursor_open: [I32, [PTR, I32, U64, PTR]],
      graph_lite_cursor_next: [I32, [PTR, PTR]],
      graph_lite_cursor_drain: [I32, [PTR, PTR, U64, PTR]],
      graph_lite_cursor_destroy: [VOID, [PTR]],
      graph_lite_traversal_open: [I32, [PTR, U64, I32, I32, I32, U64, I32, U64, U64, U64, PTR]],
      graph_lite_traversal_next: [I32, [PTR, PTR]],
      graph_lite_traversal_partial: [I32, [PTR, PTR]],
      graph_lite_traversal_destroy: [VOID, [PTR]],
      graph_lite_any_path: [I32, [PTR, U64, U64, I32, I32, U64, I32, U64, PTR, U64, PTR]],
      graph_lite_shortest_path: [I32, [PTR, U64, U64, I32, I32, U64, I32, U64, PTR, U64, PTR]],
      graph_lite_filter_create: [I32, [PTR]],
      graph_lite_filter_destroy: [VOID, [PTR]],
      graph_lite_filter_add_node_tag: [I32, [PTR, U64]],
      graph_lite_filter_add_edge_tag: [I32, [PTR, U64]],
      graph_lite_traversal_open_filtered: [I32, [PTR, U64, I32, I32, PTR, U64, U64, PTR]],
      graph_lite_shortest_path_filtered: [I32, [PTR, U64, U64, I32, PTR, PTR, U64, PTR]],
    }.freeze

    @functions = nil
    LOAD_LOCK = Mutex.new

    # An address the library handed out, on its way back to the library. Only
    # the owning Lease makes one.
    Address = Struct.new(:value)

    class << self
      # Loads the shared library and binds every entry point, once per process.
      # `path` wins, then $GRAPH_LITE_LIBRARY, then the platform loader's search
      # for the default name. Called implicitly on first use. Naming the bound
      # library again is a no-op; naming another one raises, because live
      # handles belong to the library that made them.
      def load(path = nil)
        target = target_for(path)
        # One thread checks, binds and publishes at a time: two first loads of
        # different builds must not both pass the check.
        LOAD_LOCK.synchronize do
          if @functions
            return self if target == @path

            raise LibraryLoadError,
                  "graph-lite is already bound to '#{@path}' in this process; cannot load " \
                  "'#{target}' as well. Choose the library before the first graph-lite call."
          end
          handle = open_library(target)
          functions = SIGNATURES.to_h do |name, (returns, arguments)|
            [name, [Fiddle::Function.new(address_of(handle, name, target), arguments, returns),
                    arguments, returns]]
          end
          @path = target
          @functions = functions
        end
        self
      end

      # The bound library's path, or nil before the first load.
      attr_reader :path

      # Calls one entry point, validating every integer and string argument. A
      # Handle argument is passed as its pointer and kept alive until the call
      # returns: Fiddle releases the GVL, so another thread may close it meanwhile.
      def call(name, *values)
        load unless @functions
        function, arguments, returns = @functions.fetch(name)
        unless values.size == arguments.size
          raise ArgumentError, "#{name} takes #{arguments.size} arguments, got #{values.size}"
        end

        leases = []
        begin
          converted = values.each_with_index.map do |value, index|
            next convert(value, arguments[index]) unless value.is_a?(Handle)

            lease = value.send(:lease)
            address = lease.borrow(value.class.name)
            leases << lease
            address
          end
          result = function.call(*converted)
          returns == STR ? result.to_s : result
        ensure
          leases.each(&:give_back)
        end
      end

      private

      # What to hand the loader. An EXPLICIT path -- the argument or the
      # environment variable -- is canonicalized, so two spellings of one file
      # compare equal. The fallback name is passed through untouched: resolving
      # it here would find a same-named file in the working directory, which
      # the platform loader's search deliberately does not.
      def target_for(path)
        explicit = path || ENV.fetch(LIBRARY_ENV, nil)
        return default_name if explicit.nil? || explicit.to_s.empty?

        explicit = explicit.to_s
        File.exist?(explicit) ? File.realpath(explicit) : explicit
      end

      def default_name
        case RbConfig::CONFIG["host_os"]
        when /darwin/ then "libgraph-lite.dylib"
        when /mswin|mingw|cygwin/ then "graph-lite.dll"
        else "libgraph-lite.so"
        end
      end

      def open_library(target)
        Fiddle.dlopen(target)
      rescue Fiddle::DLError => e
        raise LibraryLoadError,
              "cannot load the graph-lite shared library '#{target}': #{e.message}. " \
              "Set #{LIBRARY_ENV} to its full path or call GraphLite.load_library(path)."
      end

      def address_of(handle, name, target)
        handle[name.to_s]
      rescue Fiddle::DLError
        raise LibraryLoadError,
              "'#{target}' does not export #{name}: it is older than this binding. " \
              "Load a graph-lite build that matches."
      end

      def convert(value, type)
        return text(value) if type == STR

        return pointer(value) if type == PTR

        range = RANGES[type]
        return value unless range

        raise TypeError, "expected an Integer, got #{value.class} (#{value.inspect})" unless value.is_a?(Integer)
        raise RangeError, "#{value} is outside #{range}" unless range.cover?(value)

        value
      end

      # A pointer argument is a buffer, NULL or an owned address. A bare
      # Integer is refused: Fiddle would pass it through as an address.
      def pointer(value)
        case value
        when nil, String then value
        when Address then value.value
        else raise TypeError, "expected a graph-lite handle, got #{value.class} (#{value.inspect})"
        end
      end

      def text(value)
        raise TypeError, "expected a String, got #{value.class} (#{value.inspect})" unless value.is_a?(String)

        bytes = value.encoding == Encoding::BINARY ? value : value.encode(Encoding::UTF_8)
        if bytes.include?("\0")
          raise ArgumentError, "#{value.inspect} contains a NUL byte; the C ABI would truncate it there"
        end

        bytes
      end
    end

    # Out-parameter buffers: a mutable String the library writes into.
    module Out
      module_function

      def u64 = "\0" * 8
      def i64 = "\0" * 8
      def f64 = "\0" * 8
      def i32 = "\0" * 4
      def pointer = "\0" * Fiddle::SIZEOF_VOIDP
      def usize = "\0" * Fiddle::SIZEOF_SIZE_T
      def ids(count) = "\0" * (8 * count)
    end
  end
end
