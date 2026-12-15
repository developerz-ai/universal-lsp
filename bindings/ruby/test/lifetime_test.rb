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
    pointer = ->(value) { value.is_a?(GraphLite::Handle) ? address_of(value) : value }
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

  def test_a_pointer_cannot_be_adopted_from_outside
    GraphLite::Graph.open do |g|
      address = address_of(g)
      assert_raises(NoMethodError) { GraphLite::Graph.wrap(address) }
      assert_raises(NoMethodError) { GraphLite::Traversal.new(address) }
      refute_respond_to g, :address
    end
  end

  def test_close_waits_for_a_call_in_flight_on_another_thread
    g = GraphLite::Graph.new
    address = address_of(g)
    started = Queue.new
    finish = Queue.new
    blocked = lambda do |*|
      started << true
      finish.pop
      7
    end
    spied(:graph_lite_graph_destroy) do |released|
      # The reader holds the borrow ABI.call takes around every native call.
      reader = Thread.new do
        lease = g.lease
        lease.borrow("Graph")
        begin
          blocked.call
        ensure
          lease.give_back
        end
      end
      started.pop
      g.close
      assert_predicate g, :closed?
      assert_empty released, "released under a call still using it"
      assert_raises(GraphLite::ClosedError) { g.add_node(1) }
      finish << true
      assert_equal 7, reader.value
      assert_equal [[address]], released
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
