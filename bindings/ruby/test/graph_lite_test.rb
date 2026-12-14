# frozen_string_literal: true

# Exercises the whole wrapper against the real shared library.
#   GRAPH_LITE_LIBRARY=/path/to/libgraph-lite.so ruby -Ilib test/graph_lite_test.rb

require "minitest/autorun"
require "tmpdir"
require "graph_lite"

class GraphLiteTest < Minitest::Test
  def setup
    @graph = GraphLite::Graph.new
  end

  def teardown
    @graph.close
  end

  # a -> b -> c ...; returns the node ids.
  def chain(graph, length, node_tag: 1, edge_tag: 10)
    nodes = Array.new(length) { graph.add_node(node_tag) }
    nodes.each_cons(2) { |source, target| graph.add_edge(source, target, edge_tag) }
    nodes
  end

  def test_version_matches_the_loaded_library
    major, minor, patch = GraphLite.version
    assert_equal "#{major}.#{minor}.#{patch}", GraphLite.version_string
    GraphLite.check_version(major, minor, patch)
    error = assert_raises(GraphLite::VersionMismatchError) { GraphLite.check_version(major, minor, patch + 1) }
    assert_equal 6, error.status
    assert_equal :version_mismatch, error.status_name
    assert_operator GraphLite.format_version, :>=, 2
    refute_empty GraphLite.status_string(3)
    refute_empty GraphLite.status_string(12_345)
  end

  def test_a_missing_library_names_the_fix
    error = assert_raises(GraphLite::LibraryLoadError) { GraphLite.load_library("/nonexistent/libgraph-lite.so") }
    assert_includes error.message, "GRAPH_LITE_LIBRARY"
    assert_equal 0, @graph.node_count
  end

  def test_nodes_and_edges
    g = @graph
    a = g.add_node(7)
    b = g.add_node((2**64) - 1)
    edge = g.add_edge(a, b, 30)
    assert_equal [2, 1], [g.node_count, g.edge_count]
    assert_equal (2**64) - 1, g.node_tag(b)
    assert_equal [a, b, 30], g.edge_info(edge)
    assert_equal [edge], g.out_edges(a)
    assert_equal [edge], g.in_edges(b)
    assert_empty g.in_edges(a)
    assert_equal [1, 0], [g.out_degree(a), g.in_degree(a)]
    assert_equal [b], g.out_neighbors(a)
    assert_equal [a], g.in_neighbors(b)
    assert_operator g.memory_usage, :>, 0
    g.remove_edge(edge)
    assert_equal 0, g.edge_count
    g.remove_node(a)
    assert_equal 1, g.node_count
  end

  def test_a_missing_id_raises_not_found_with_its_status
    error = assert_raises(GraphLite::NotFoundError) { @graph.node_tag(99) }
    assert_equal 3, error.status
    assert_equal "graph_lite_node_tag", error.operation
    assert_includes error.message, "status 3"
    %i[remove_node remove_edge out_edges out_neighbors in_degree edge_info].each do |name|
      assert_raises(GraphLite::NotFoundError) { @graph.public_send(name, 99) }
    end
  end

  def test_an_out_of_range_integer_is_refused_before_the_call
    assert_raises(RangeError) { @graph.add_node(-1) }
    assert_raises(RangeError) { @graph.add_node(2**64) }
    assert_raises(TypeError) { @graph.add_node(1.5) }
    assert_equal 0, @graph.node_count
  end

  def test_many_neighbors_grow_the_buffer
    hub = @graph.add_node(1)
    spokes = Array.new(300) { @graph.add_node(2) }
    edges = spokes.map { |spoke| @graph.add_edge(hub, spoke, 5) }
    assert_equal edges, @graph.out_edges(hub)
    assert_equal spokes, @graph.out_neighbors(hub).sort
  end

  def test_each_value_kind_round_trips
    node = @graph.add_node(1)
    values = { "int" => -(2**63), "double" => 2.5, "yes" => true, "no" => false,
               "text" => "naïve \u{1F600}", "" => "empty key" }
    values.each { |key, value| @graph.set_property(:node, node, key, value) }
    values.each do |key, value|
      got = @graph.get_property(:node, node, key)
      assert_equal value, got
      assert_instance_of value.class, got
    end
    assert_equal :bool, @graph.property_kind(:node, node, "yes")
    assert_equal :string, @graph.property_kind(:node, node, "text")
    assert_equal Encoding::UTF_8, @graph.get_property(:node, node, "text").encoding
  end

  def test_edge_properties_overwrite_and_remove
    node = @graph.add_node(1)
    edge = @graph.add_edge(node, node, 3)
    @graph.set_property(:edge, edge, "weight", 1)
    @graph.set_property(:edge, edge, "weight", "heavy")
    assert_equal "heavy", @graph.get_property(:edge, edge, "weight")
    @graph.remove_property(:edge, edge, "weight")
    assert_raises(GraphLite::NotFoundError) { @graph.get_property(:edge, edge, "weight") }
  end

  def test_bad_values_are_refused_at_the_boundary
    node = @graph.add_node(1)
    assert_raises(TypeError) { @graph.set_property(:node, node, "k", [1]) }
    error = assert_raises(ArgumentError) { @graph.set_property(:node, node, "k", "a\0b") }
    assert_includes error.message, "NUL"
    assert_raises(RangeError) { @graph.set_property(:node, node, "k", 2**63) }
    assert_raises(ArgumentError) { @graph.set_property(:vertex, node, "k", 1) }
    assert_raises(GraphLite::NotFoundError) { @graph.get_property(:node, node, "k") }
  end

  def test_cursors_iterate_drain_and_outlive_the_graph
    g = GraphLite::Graph.new
    nodes = chain(g, 4)
    assert_equal nodes, g.nodes.to_a
    assert_equal 3, g.edges.count
    assert_equal [nodes[1]], g.cursor(:out_neighbors, nodes[0]).to_a
    assert_equal [nodes[0]], g.cursor(:in_neighbors, nodes[1]).to_a
    assert_equal g.out_edges(nodes[0]), g.cursor(:out_edges, nodes[0]).to_a
    assert_equal g.in_edges(nodes[1]), g.cursor(:in_edges, nodes[1]).to_a
    held = nil
    g.nodes do |cursor|
      held = cursor
      assert_equal nodes[0], cursor.next_id
      assert_equal nodes[1..], cursor.drain
      assert_empty cursor.drain
      assert_nil cursor.next_id
    end
    assert_predicate held, :closed?
    assert_equal nodes.first(2), g.nodes.lazy.first(2)
    survivor = g.nodes
    g.close
    assert_equal nodes, survivor.to_a
    assert_raises(GraphLite::NotFoundError) { @graph.cursor(:out_edges, 99) }
  end

  def test_traversal_orders_limits_and_filters
    g = @graph
    root = g.add_node(1)
    left = g.add_node(1)
    right = g.add_node(2)
    leaf = g.add_node(1)
    g.add_edge(root, left, 10)
    g.add_edge(root, right, 20)
    g.add_edge(left, leaf, 10)
    assert_equal [root, left, right, leaf], g.traverse(root).to_a
    assert_equal [root, left, right, leaf], g.traverse(root, order: :depth_first).sort
    assert_equal [leaf, left, root], g.traverse(leaf, direction: :reverse).to_a
    assert_equal [root, left, leaf], g.traverse(root, edge_tag: 10).to_a
    assert_equal [root, right], g.traverse(root, node_tag: 2).to_a
    limited = g.traverse(root, max_depth: 1)
    assert_equal [root, left, right], limited.to_a
    assert_predicate limited, :partial?
    whole = g.traverse(root)
    assert_equal 4, whole.count
    refute_predicate whole, :partial?
    assert_equal 2, g.traverse(root, max_results: 2).count
    GraphLite::Filter.open(edge_tags: [10, 20], node_tags: [1]) do |only|
      assert_equal [root, left, leaf], g.traverse(root, filter: only).to_a
      assert_raises(ArgumentError) { g.traverse(root, filter: only, node_tag: 1) }
    end
    assert_raises(GraphLite::NotFoundError) { g.traverse(99) }
    assert_raises(ArgumentError) { g.traverse(root, order: :sideways) }
  end

  def test_paths
    g = @graph
    nodes = chain(g, 40)
    g.add_edge(nodes[0], nodes[39], 99)
    assert_equal [nodes[0], nodes[39]], g.shortest_path(nodes[0], nodes[39])
    assert_equal nodes, g.shortest_path(nodes[0], nodes[39], edge_tag: 10)
    assert_equal nodes.reverse, g.shortest_path(nodes[39], nodes[0], direction: :reverse, edge_tag: 10)
    found = g.any_path(nodes[0], nodes[39])
    assert_equal [nodes[0], nodes[39]], [found.first, found.last]
    assert_equal nodes, g.any_path(nodes[0], nodes[39], edge_tag: 10)
    assert_nil g.shortest_path(nodes[39], nodes[0])
    assert_nil g.any_path(nodes[39], nodes[0])
    GraphLite::Filter.open(edge_tags: [10]) do |only|
      assert_equal nodes, g.shortest_path(nodes[0], nodes[39], filter: only)
    end
    GraphLite::Filter.open(edge_tags: [12_345]) do |none|
      assert_nil g.shortest_path(nodes[0], nodes[39], filter: none)
    end
    assert_raises(GraphLite::NotFoundError) { g.shortest_path(nodes[0], 9999) }
  end

  def test_a_snapshot_stays_frozen_and_read_only
    node = @graph.add_node(1)
    @graph.set_property(:node, node, "name", "before")
    @graph.snapshot do |frozen|
      @graph.add_node(2)
      @graph.set_property(:node, node, "name", "after")
      assert_equal [2, 1], [@graph.node_count, frozen.node_count]
      assert_equal "before", frozen.get_property(:node, node, "name")
      error = assert_raises(GraphLite::ReadOnlyError) { frozen.add_node(3) }
      assert_equal :read_only, error.status_name
    end
  end

  def test_a_snapshot_outlives_its_source_and_serves_threads
    source = GraphLite::Graph.new
    nodes = chain(source, 50)
    frozen = source.snapshot
    source.close
    seen = Array.new(4) { Thread.new { frozen.traverse(nodes[0]).to_a } }.map(&:value)
    assert_equal [nodes] * 4, seen
    frozen.close
  end

  def test_a_batch_applies_all_or_nothing
    g = @graph
    first, second = g.reserve_node_ids(2).to_a
    edge = g.reserve_edge_ids(1).first
    GraphLite::Batch.open do |batch|
      batch.add_node(first, 1).add_node(second, 2).add_edge(edge, first, second, 9)
      batch.set_property(:node, first, "n", 5).set_property(:edge, edge, "w", 0.5)
      batch.set_property(:node, second, "ok", true).set_property(:node, second, "s", "text")
      assert_equal 7, batch.size
      g.apply(batch)
    end
    assert_equal [2, 1], [g.node_count, g.edge_count]
    assert_in_delta 0.5, g.get_property(:edge, edge, "w")
    assert_equal true, g.get_property(:node, second, "ok")
    assert_equal "text", g.get_property(:node, second, "s")

    GraphLite::Batch.open do |refused|
      refused.remove_edge(edge).remove_node(first).remove_node(9999)
      error = assert_raises(GraphLite::NotFoundError) { g.apply(refused) }
      assert_equal 2, error.batch_index
      assert_includes error.message, "batch operation 2"
    end
    assert_equal [2, 1], [g.node_count, g.edge_count]

    GraphLite::Batch.open { |removal| g.apply(removal.remove_edge(edge).remove_node(first)) }
    assert_equal [1, 0], [g.node_count, g.edge_count]
  end

  def test_compaction_keeps_every_answer
    nodes = chain(@graph, 20)
    @graph.remove_node(nodes[0])
    assert_operator @graph.compaction_debt, :>=, 0.0
    @graph.compact
    @graph.add_node(1)
    assert_equal 20, @graph.node_count
    assert_equal nodes[1..], @graph.traverse(nodes[1]).to_a
    @graph.snapshot { |frozen| assert_raises(GraphLite::ReadOnlyError) { frozen.compact } }
  end

  def test_save_and_load_round_trip
    Dir.mktmpdir do |directory|
      path = File.join(directory, "saved.bin")
      nodes = chain(@graph, 5)
      @graph.set_property(:node, nodes[0], "label", "alpha")
      assert_equal @graph.save(path), File.size(path)
      loaded = GraphLite::Graph.load(path)
      assert_equal [5, 4], [loaded.node_count, loaded.edge_count]
      assert_equal "alpha", loaded.get_property(:node, nodes[0], "label")
      assert_equal nodes, loaded.traverse(nodes[0]).to_a
      assert_equal nodes.last + 1, loaded.add_node(1)
      loaded.close

      File.truncate(path, File.size(path) / 2)
      error = assert_raises(GraphLite::CorruptError) { GraphLite::Graph.load(path) }
      assert_equal :corrupt, error.status_name
      assert_kind_of Integer, error.offset
      assert_raises(GraphLite::IoError) { GraphLite::Graph.load(File.join(directory, "absent.bin")) }
    end
  end

  def test_an_empty_graph_has_empty_results
    assert_empty @graph.pagerank
    assert_equal GraphLite::Partition.new({}, 0), @graph.strongly_connected_components
    assert_empty @graph.k_hop_count([])
  end

  def test_pagerank
    hub = @graph.add_node(1)
    spokes = Array.new(4) { @graph.add_node(1) }
    spokes.each { |spoke| @graph.add_edge(spoke, hub, 1) }
    scores = @graph.pagerank
    assert_in_delta 1.0, scores.values.sum, 1e-4
    assert_equal hub, scores.max_by { |_, score| score }.first
    seeded = @graph.pagerank(seeds: [spokes[0]], max_iterations: 50, tolerance: 0)
    assert_operator seeded[spokes[0]], :>, seeded[spokes[1]]
    assert_raises(GraphLite::NotFoundError) { @graph.pagerank(seeds: [9999]) }
    assert_raises(GraphLite::InvalidArgumentError) { @graph.pagerank(damping: 1.5) }
  end

  def test_components_and_communities
    g = @graph
    a, b, c = chain(g, 3)
    g.add_edge(c, a, 10)
    lone = g.add_node(2)
    d = g.add_node(1)
    g.add_edge(c, d, 10)
    strong = g.strongly_connected_components
    assert_equal 3, strong.count
    assert_equal({ a => a, b => a, c => a, lone => lone, d => d }, strong.labels)
    weak = g.weakly_connected_components
    assert_equal 2, weak.count
    assert_equal a, weak.labels[d]
    communities = g.label_propagation(max_iterations: 20)
    assert_equal [a, b, c, lone, d], communities.labels.keys
    assert_equal communities.labels.values.uniq.size, communities.count
    GraphLite::Filter.open(node_tags: [2]) do |only|
      assert_equal GraphLite::Partition.new({ lone => lone }, 1), g.weakly_connected_components(filter: only)
    end
  end

  def test_k_hop_count
    nodes = chain(@graph, 6)
    assert_equal [2, 1], @graph.k_hop_count([nodes[0], nodes[4]], max_hops: 2)
    assert_equal [5], @graph.k_hop_count([nodes[0]])
    assert_equal [5], @graph.k_hop_count([nodes[5]], direction: :reverse)
    assert_raises(GraphLite::NotFoundError) { @graph.k_hop_count([9999]) }
    assert_raises(RangeError) { @graph.k_hop_count([-1]) }
  end

  def test_a_closed_handle_refuses_use_and_closes_twice_safely
    g = GraphLite::Graph.new
    g.close
    g.close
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

  def test_an_abandoned_handle_is_released_by_its_finalizer
    released = []
    address = 12_345
    original = GraphLite::ABI.method(:call)
    GraphLite::ABI.define_singleton_method(:call) { |name, *arguments| released << [name, *arguments] }
    begin
      GraphLite::Handle.releaser(address, :graph_lite_graph_destroy).call(0)
    ensure
      GraphLite::ABI.define_singleton_method(:call, original)
    end
    assert_equal [[:graph_lite_graph_destroy, address]], released
  end
end
