# frozen_string_literal: true

# Handle lifetime and library loading, observed at the native boundary.
#   GRAPH_LITE_LIBRARY=/path/to/libgraph-lite.so ruby -Ilib test/lifetime_test.rb

require "minitest/autorun"
require "fileutils"
require "open3"
require "rbconfig"
require "tmpdir"
require "graph_lite"

class LifetimeTest < Minitest::Test
  # Records the arguments of every call of one entry point. The real one still
  # runs unless `replacement` stands in for it.
  def spied(name, replacement = nil)
    calls = []
    pointer = lambda do |value|
      next address_of(value) if value.is_a?(GraphLite::Handle)

      value.is_a?(GraphLite::ABI::Address) ? value.value : value
    end
    original = GraphLite::ABI.method(:call)
    GraphLite::ABI.define_singleton_method(:call) do |called, *arguments|
      next original.call(called, *arguments) unless called == name

      # A Handle argument is recorded as the pointer the library receives.
      calls << arguments.map(&pointer)
      replacement ? replacement.call(*arguments) : original.call(called, *arguments)
    end
    yield calls
  ensure
    GraphLite::ABI.define_singleton_method(:call, original)
  end

  def address_of(handle) = handle.instance_variable_get(:@lease).address

  def test_a_closed_handle_refuses_use_and_closes_twice_safely
    g = GraphLite::Graph.new
    address = address_of(g)
    spied(:graph_lite_graph_destroy) do |released|
      g.close
      g.close
      assert_equal [[address]], released
    end
    assert_predicate g, :closed?
    assert_raises(GraphLite::ClosedError) { g.add_node(1) }
    assert_raises(GraphLite::ClosedError) { g.node_count }
  end

  def test_open_closes_at_the_end_of_its_block
    held = nil
    result = GraphLite::Graph.open do |g|
      held = g
      g.add_node(1)
    end
    assert_equal 1, result
    assert_predicate held, :closed?
  end

  def test_abandoned_handles_are_released_by_their_finalizers
    spied(:graph_lite_graph_destroy) do |released|
      # Made on another thread so no stale stack slot of this one keeps them alive.
      created = Thread.new { Array.new(200) { address_of(GraphLite::Graph.new) } }.value
      10.times { GC.start }
      collected = released.flatten & created
      refute_empty collected, "no abandoned graph reached graph_lite_graph_destroy"
    end
  end

  def test_a_handle_cannot_be_copied
    g = GraphLite::Graph.new
    node = g.add_node(1)
    spied(:graph_lite_graph_destroy) do |released|
      assert_raises(TypeError) { g.dup }
      assert_raises(TypeError) { g.clone }
      assert_raises(TypeError) { GraphLite::Filter.new.dup }
      assert_equal 1, g.node_tag(node)
      g.close
      assert_equal 1, released.count { |arguments| arguments == [address_of(g)] }
    end
  end

  # Ruby copies an object's finalizer before it asks initialize_copy, so a refused
  # copy used to take the original's native handle with it when it was collected.
  def test_collecting_a_refused_copy_leaves_the_original_open
    GraphLite::Graph.open do |g|
      node = g.add_node(1)
      spied(:graph_lite_graph_destroy) do |released|
        # Made on another thread so no stale stack slot of this one keeps them alive.
        Thread.new do
          200.times do
            assert_raises(TypeError) { g.dup }
            assert_raises(TypeError) { g.clone }
          end
        end.join
        10.times { GC.start }
        refute_includes released, [address_of(g)]
      end
      refute_predicate g, :closed?
      assert_equal 1, g.node_tag(node)
    end
  end

  def test_a_pointer_cannot_be_adopted_from_outside
    GraphLite::Graph.open do |g|
      address = address_of(g)
      assert_raises(NoMethodError) { GraphLite::Graph.wrap(address) }
      refute_respond_to g, :address
      refute_respond_to g, :lease
      walk = g.traverse(g.add_node(1))
      spied(:graph_lite_traversal_destroy) do |released|
        assert_raises(NoMethodError) { GraphLite::Traversal.new(address_of(walk)) }
        assert_raises(NoMethodError) { GraphLite::Traversal.open(address_of(walk)) }
        assert_raises(NoMethodError) { GraphLite::Traversal.open(address_of(walk)) { |copy| copy } }
        walk.close
        # The GC may finalize an earlier, unrelated walk meanwhile: count this one.
        assert_equal 1, released.count([address_of(walk)])
      end
    end
  end

  # Stands `callable` in for one bound native function, under the real ABI.call.
  def with_native(name, callable)
    table = GraphLite::ABI.instance_variable_get(:@functions)
    bound = table.fetch(name)
    table[name] = [callable, *bound.drop(1)]
    yield
  ensure
    table[name] = bound
  end

  def test_close_waits_for_a_call_in_flight_on_another_thread
    g = GraphLite::Graph.new
    address = address_of(g)
    started = Queue.new
    finish = Queue.new
    blocked = lambda do |pointer|
      started << pointer
      finish.pop
      7
    end
    spied(:graph_lite_graph_destroy) do |released|
      with_native(:graph_lite_node_count, blocked) do
        reader = Thread.new { g.node_count }
        assert_equal address, started.pop
        g.close
        assert_predicate g, :closed?
        assert_empty released, "released under a call still using it"
        assert_raises(GraphLite::ClosedError) { g.add_node(1) }
        finish << true
        assert_equal 7, reader.value
        assert_equal [[address]], released
      end
    end
  end

  def test_a_native_call_borrows_every_handle_it_is_given
    borrowed = []
    lease_class = GraphLite::Lease
    original = lease_class.instance_method(:borrow)
    lease_class.define_method(:borrow) do |owner|
      borrowed << owner
      original.bind_call(self, owner)
    end
    begin
      GraphLite::Graph.open do |g|
        node = g.add_node(1)
        GraphLite::Filter.open(node_tags: [1]) do |only|
          borrowed.clear
          g.traverse(node, filter: only).close
        end
      end
    ensure
      lease_class.define_method(:borrow, original)
    end
    assert_equal %w[GraphLite::Graph GraphLite::Filter], borrowed.first(2)
  end

  def test_only_a_handle_of_the_right_kind_is_marshalled_as_a_pointer
    GraphLite::Graph.open do |g|
      node = g.add_node(1)
      batch = GraphLite::Batch.new
      only = GraphLite::Filter.new
      spied(:graph_lite_batch_apply) do |applies|
        [node, only, nil, "batch", g].each { |wrong| assert_raises(TypeError) { g.apply(wrong) } }
        assert_empty applies
        g.apply(batch)
        assert_equal 1, applies.size
      end
      [node, batch, "filter"].each do |wrong|
        assert_raises(TypeError) { g.traverse(node, filter: wrong) }
        assert_raises(TypeError) { g.shortest_path(node, node, filter: wrong) }
        assert_raises(TypeError) { g.pagerank(filter: wrong) }
        assert_raises(TypeError) { g.weakly_connected_components(filter: wrong) }
        assert_raises(TypeError) { g.k_hop_count([node], filter: wrong) }
      end
      assert_raises(TypeError) { GraphLite::Cursor.new(address_of(g), :nodes) }
      assert_raises(TypeError) { GraphLite::ABI.call(:graph_lite_node_count, address_of(g)) }
    end
  end

  def test_the_seed_count_is_the_packed_buffer_s_whatever_a_conversion_does
    GraphLite::Graph.open do |g|
      seeds = [g.add_node(1)]
      later = g.add_node(1)
      growing = Object.new
      growing.define_singleton_method(:to_f) do
        seeds << later
        1e-6
      end
      growing.define_singleton_method(:to_r) { to_f.to_r }
      growing.define_singleton_method(:to_str) { raise TypeError }
      spied(:graph_lite_pagerank) do |calls|
        g.pagerank(seeds: seeds, tolerance: growing)
        refute_empty calls
        calls.each { |arguments| assert_equal arguments[5].bytesize / 8, arguments[6] }
      end
      spied(:graph_lite_k_hop_count) do |calls|
        g.k_hop_count(seeds)
        calls.each { |arguments| assert_equal arguments[3].bytesize / 8, arguments[4] }
      end
    end
  end

  def test_result_buffers_are_sized_for_the_admitted_nodes
    GraphLite::Graph.open do |g|
      50.times { g.add_node(1) }
      lone = g.add_node(2)
      GraphLite::Filter.open(node_tags: [2]) do |only|
        spied(:graph_lite_wcc) do |calls|
          assert_equal GraphLite::Partition.new({ lone => lone }, 1),
                       g.weakly_connected_components(filter: only)
          assert_equal [0, 1], calls.map { |arguments| arguments[4] }
        end
        spied(:graph_lite_pagerank) do |calls|
          assert_equal [lone], g.pagerank(filter: only).keys
          assert_equal [0, 1], calls.map { |arguments| arguments[9] }
        end
      end
    end
  end

  def test_the_bound_library_cannot_be_replaced
    bound = GraphLite::ABI.path || GraphLite.load_library.path
    assert_same GraphLite::ABI, GraphLite.load_library(bound)
    Dir.mktmpdir do |directory|
      other = File.join(directory, "libgraph-lite-other.so")
      FileUtils.cp(bound, other)
      GraphLite::Graph.open do |g|
        error = assert_raises(GraphLite::LibraryLoadError) { GraphLite.load_library(other) }
        assert_includes error.message, bound
        assert_includes error.message, File.realpath(other)
        assert_equal 1, g.add_node(1)
      end
    end
  end

  def run_ruby(script, directory, without_env: false)
    environment = without_env ? { "GRAPH_LITE_LIBRARY" => nil } : {}
    output, status = Open3.capture2e(environment, RbConfig.ruby, "-I", File.expand_path("../lib", __dir__),
                                     "-e", script, chdir: directory)
    assert_predicate status, :success?, output
    output
  end

  def test_a_default_named_library_in_the_working_directory_is_not_loaded
    bound = GraphLite::ABI.path || GraphLite.load_library.path
    default = GraphLite::ABI.send(:default_name)
    Dir.mktmpdir do |directory|
      planted = File.join(directory, default)
      FileUtils.cp(bound, planted)
      script = <<~RUBY
        require "graph_lite"
        begin
          GraphLite.version
        rescue GraphLite::LibraryLoadError => e
          puts "refused \#{e.message}"
        end
        puts "bound \#{GraphLite::ABI.path.inspect}"
      RUBY
      output = run_ruby(script, directory, without_env: true)
      refute_includes output, File.realpath(directory)
      refute_includes output, directory
      assert_includes output, "bound"
      # The same file IS loaded when it is named explicitly.
      explicit = run_ruby(%(require "graph_lite"; puts GraphLite.load_library(#{default.inspect}).path),
                          directory, without_env: true)
      assert_includes explicit, File.realpath(planted)
    end
  end

  def test_two_first_loads_of_different_builds_cannot_both_win
    bound = GraphLite::ABI.path || GraphLite.load_library.path
    Dir.mktmpdir do |directory|
      other = File.join(directory, "libgraph-lite-other.so")
      FileUtils.cp(bound, other)
      script = <<~RUBY
        require "graph_lite"
        real = Fiddle.method(:dlopen)
        first_inside = Queue.new
        second_done = Queue.new
        entered = false
        Fiddle.define_singleton_method(:dlopen) do |target|
          unless entered
            entered = true
            first_inside << true
            second_done.pop(timeout: 1) # serialized: the second cannot finish meanwhile
          end
          real.call(target)
        end
        outcome = {}
        load = lambda do |name, path|
          GraphLite.load_library(path)
          outcome[name] = "bound"
        rescue GraphLite::LibraryLoadError
          outcome[name] = "refused"
        end
        first = Thread.new { load.call(:first, #{bound.inspect}) }
        first_inside.pop
        load.call(:second, #{other.inspect})
        second_done << true
        first.join
        puts "\#{outcome[:first]} \#{outcome[:second]}"
      RUBY
      assert_equal "bound refused", run_ruby(script, directory).strip
    end
  end

  def test_a_missing_library_names_the_fix
    script = <<~RUBY
      require "graph_lite"
      begin
        GraphLite.load_library("/nonexistent/libgraph-lite.so")
      rescue GraphLite::LibraryLoadError => e
        puts e.message
      end
    RUBY
    output, status = Open3.capture2(RbConfig.ruby, "-I", File.expand_path("../lib", __dir__), "-e", script)
    assert_predicate status, :success?
    assert_includes output, "/nonexistent/libgraph-lite.so"
    assert_includes output, "GRAPH_LITE_LIBRARY"
  end
end
