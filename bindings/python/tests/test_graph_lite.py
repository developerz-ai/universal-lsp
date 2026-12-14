"""Exercises the whole wrapper against the real shared library.

Run with GRAPH_LITE_LIBRARY set to the built library:
    GRAPH_LITE_LIBRARY=/path/to/libgraph-lite.so python3 -m unittest discover -s tests
"""

import gc
import os
import tempfile
import threading
import unittest

import graph_lite as gl
from graph_lite import CursorKind, Direction, Graph, Kind, Order, Status


def chain(graph, length, node_tag=1, edge_tag=10):
    """a -> b -> c ...; returns the node ids."""
    nodes = [graph.add_node(node_tag) for _ in range(length)]
    for source, target in zip(nodes, nodes[1:]):
        graph.add_edge(source, target, edge_tag)
    return nodes


class LibraryTest(unittest.TestCase):
    def test_version_matches_the_loaded_library(self):
        major, minor, patch = gl.version()
        self.assertEqual(gl.version_string(), f"{major}.{minor}.{patch}")
        gl.check_version(major, minor, patch)
        with self.assertRaises(gl.VersionMismatchError) as raised:
            gl.check_version(major, minor, patch + 1)
        self.assertEqual(raised.exception.status, Status.VERSION_MISMATCH)
        self.assertGreaterEqual(gl.format_version(), 2)

    def test_status_string_is_readable_for_an_unknown_code(self):
        self.assertTrue(gl.status_string(Status.NOT_FOUND))
        self.assertTrue(gl.status_string(12345))

    def test_a_missing_library_names_the_fix(self):
        with self.assertRaises(gl.LibraryLoadError) as raised:
            gl.load_library("/nonexistent/libgraph-lite.so")
        self.assertIn("GRAPH_LITE_LIBRARY", str(raised.exception))
        gl.load_library()  # restore the real one for the tests that follow


class ModelTest(unittest.TestCase):
    def setUp(self):
        self.graph = Graph()
        self.addCleanup(self.graph.close)

    def test_nodes_and_edges(self):
        g = self.graph
        a, b = g.add_node(7), g.add_node(2**64 - 1)
        edge = g.add_edge(a, b, 30)
        self.assertEqual((g.node_count, g.edge_count), (2, 1))
        self.assertEqual(g.node_tag(b), 2**64 - 1)
        self.assertEqual(g.edge_info(edge), (a, b, 30))
        self.assertEqual(g.out_edges(a), [edge])
        self.assertEqual(g.in_edges(b), [edge])
        self.assertEqual(g.in_edges(a), [])
        self.assertEqual((g.out_degree(a), g.in_degree(a)), (1, 0))
        self.assertEqual(g.out_neighbors(a), [b])
        self.assertEqual(g.in_neighbors(b), [a])
        self.assertGreater(g.memory_usage(), 0)
        g.remove_edge(edge)
        self.assertEqual(g.edge_count, 0)
        g.remove_node(a)
        self.assertEqual(g.node_count, 1)

    def test_a_missing_id_raises_not_found_with_its_status(self):
        with self.assertRaises(gl.NotFoundError) as raised:
            self.graph.node_tag(99)
        self.assertEqual(raised.exception.status, Status.NOT_FOUND)
        self.assertEqual(raised.exception.operation, "graph_lite_node_tag")
        self.assertIn("status 3", str(raised.exception))
        for call in (self.graph.remove_node, self.graph.remove_edge, self.graph.out_edges,
                     self.graph.out_neighbors, self.graph.in_degree, self.graph.edge_info):
            with self.assertRaises(gl.NotFoundError):
                call(99)

    def test_an_out_of_range_integer_is_refused_before_the_call(self):
        with self.assertRaises(Exception) as raised:
            self.graph.add_node(-1)
        self.assertIn("outside", str(raised.exception))
        with self.assertRaises(Exception):
            self.graph.add_node(2**64)
        self.assertEqual(self.graph.node_count, 0)

    def test_many_neighbors_grow_the_buffer(self):
        g = self.graph
        hub = g.add_node(1)
        spokes = [g.add_node(2) for _ in range(300)]
        edges = [g.add_edge(hub, spoke, 5) for spoke in spokes]
        self.assertEqual(g.out_edges(hub), edges)
        self.assertEqual(sorted(g.out_neighbors(hub)), spokes)


class PropertyTest(unittest.TestCase):
    def setUp(self):
        self.graph = Graph()
        self.addCleanup(self.graph.close)
        self.node = self.graph.add_node(1)

    def test_each_value_kind_round_trips(self):
        g, n = self.graph, self.node
        values = {"int": -(2**63), "double": 2.5, "yes": True, "no": False,
                  "text": "naïve \U0001F600", "": "empty key"}
        for key, value in values.items():
            g.set_property(Kind.NODE, n, key, value)
        for key, value in values.items():
            got = g.get_property(Kind.NODE, n, key)
            self.assertEqual(got, value)
            self.assertIs(type(got), type(value))
        self.assertEqual(g.property_kind(Kind.NODE, n, "yes"), gl.ValueKind.BOOL)
        self.assertEqual(g.property_kind(Kind.NODE, n, "text"), gl.ValueKind.STRING)

    def test_edge_properties_overwrite_and_remove(self):
        g = self.graph
        edge = g.add_edge(self.node, self.node, 3)
        g.set_property(Kind.EDGE, edge, "weight", 1)
        g.set_property(Kind.EDGE, edge, "weight", "heavy")
        self.assertEqual(g.get_property(Kind.EDGE, edge, "weight"), "heavy")
        g.remove_property(Kind.EDGE, edge, "weight")
        with self.assertRaises(gl.NotFoundError):
            g.get_property(Kind.EDGE, edge, "weight")

    def test_bad_values_are_refused_at_the_boundary(self):
        g, n = self.graph, self.node
        with self.assertRaises(TypeError):
            g.set_property(Kind.NODE, n, "k", [1])
        with self.assertRaises(Exception) as raised:
            g.set_property(Kind.NODE, n, "k", "a\0b")
        self.assertIn("NUL", str(raised.exception))
        with self.assertRaises(Exception):
            g.set_property(Kind.NODE, n, "k", 2**63)
        with self.assertRaises(gl.NotFoundError):
            g.get_property(Kind.NODE, n, "k")


class WalkTest(unittest.TestCase):
    def setUp(self):
        self.graph = Graph()
        self.addCleanup(self.graph.close)

    def test_cursors_iterate_drain_and_outlive_the_graph(self):
        g = Graph()
        nodes = chain(g, 4)
        self.assertEqual(list(g.nodes()), nodes)
        self.assertEqual(len(list(g.edges())), 3)
        self.assertEqual(list(g.cursor(CursorKind.OUT_NEIGHBORS, nodes[0])), [nodes[1]])
        self.assertEqual(list(g.cursor(CursorKind.IN_NEIGHBORS, nodes[1])), [nodes[0]])
        self.assertEqual(list(g.cursor(CursorKind.OUT_EDGES, nodes[0])), g.out_edges(nodes[0]))
        self.assertEqual(list(g.cursor(CursorKind.IN_EDGES, nodes[1])), g.in_edges(nodes[1]))
        with g.nodes() as cursor:
            self.assertEqual(next(cursor), nodes[0])
            self.assertEqual(cursor.drain(), nodes[1:])
            self.assertEqual(cursor.drain(), [])
        self.assertTrue(cursor.closed)
        survivor = g.nodes()
        g.close()
        self.assertEqual(list(survivor), nodes)
        with self.assertRaises(gl.NotFoundError):
            self.graph.cursor(CursorKind.OUT_EDGES, 99)

    def test_traversal_orders_limits_and_filters(self):
        g = self.graph
        root = g.add_node(1)
        left, right = g.add_node(1), g.add_node(2)
        leaf = g.add_node(1)
        g.add_edge(root, left, 10)
        g.add_edge(root, right, 20)
        g.add_edge(left, leaf, 10)
        self.assertEqual(list(g.traverse(root)), [root, left, right, leaf])
        depth_first = list(g.traverse(root, order=Order.DEPTH_FIRST))
        self.assertEqual(sorted(depth_first), [root, left, right, leaf])
        self.assertEqual(list(g.traverse(leaf, direction=Direction.REVERSE)), [leaf, left, root])
        self.assertEqual(list(g.traverse(root, edge_tag=10)), [root, left, leaf])
        self.assertEqual(list(g.traverse(root, node_tag=2)), [root, right])
        limited = g.traverse(root, max_depth=1)
        self.assertEqual(list(limited), [root, left, right])
        self.assertTrue(limited.partial)
        whole = g.traverse(root)
        self.assertEqual(len(list(whole)), 4)
        self.assertFalse(whole.partial)
        self.assertEqual(len(list(g.traverse(root, max_results=2))), 2)
        with gl.Filter(edge_tags=[10, 20], node_tags=[1]) as only:
            self.assertEqual(list(g.traverse(root, filter=only)), [root, left, leaf])
            with self.assertRaises(ValueError):
                g.traverse(root, filter=only, node_tag=1)
        with self.assertRaises(gl.NotFoundError):
            g.traverse(99)

    def test_paths(self):
        g = self.graph
        nodes = chain(g, 40)
        shortcut = g.add_edge(nodes[0], nodes[39], 99)
        self.assertEqual(g.shortest_path(nodes[0], nodes[39]), [nodes[0], nodes[39]])
        self.assertEqual(g.shortest_path(nodes[0], nodes[39], edge_tag=10), nodes)
        self.assertEqual(
            g.shortest_path(nodes[39], nodes[0], direction=Direction.REVERSE, edge_tag=10),
            nodes[::-1],
        )
        found = g.any_path(nodes[0], nodes[39])
        self.assertEqual((found[0], found[-1]), (nodes[0], nodes[39]))
        self.assertEqual(g.any_path(nodes[0], nodes[39], edge_tag=10), nodes)
        self.assertIsNone(g.shortest_path(nodes[39], nodes[0]))
        self.assertIsNone(g.any_path(nodes[39], nodes[0]))
        with gl.Filter(edge_tags=[10]) as only:
            self.assertEqual(g.shortest_path(nodes[0], nodes[39], filter=only), nodes)
        with gl.Filter(edge_tags=[12345]) as none:
            self.assertIsNone(g.shortest_path(nodes[0], nodes[39], filter=none))
        with self.assertRaises(gl.NotFoundError):
            g.shortest_path(nodes[0], 9999)
        self.assertEqual(g.edge_info(shortcut)[2], 99)


class BatchTest(unittest.TestCase):
    def setUp(self):
        self.graph = Graph()
        self.addCleanup(self.graph.close)

    def test_a_snapshot_stays_frozen_and_read_only(self):
        g = self.graph
        node = g.add_node(1)
        g.set_property(Kind.NODE, node, "name", "before")
        with g.snapshot() as frozen:
            g.add_node(2)
            g.set_property(Kind.NODE, node, "name", "after")
            self.assertEqual((g.node_count, frozen.node_count), (2, 1))
            self.assertEqual(frozen.get_property(Kind.NODE, node, "name"), "before")
            with self.assertRaises(gl.ReadOnlyError) as raised:
                frozen.add_node(3)
            self.assertEqual(raised.exception.status, Status.READ_ONLY)

    def test_a_snapshot_outlives_its_source_and_serves_threads(self):
        source = Graph()
        nodes = chain(source, 50)
        frozen = source.snapshot()
        source.close()
        seen = []
        threads = [threading.Thread(target=lambda: seen.append(list(frozen.traverse(nodes[0]))))
                   for _ in range(4)]
        for thread in threads:
            thread.start()
        for thread in threads:
            thread.join()
        self.assertEqual(seen, [nodes] * 4)
        frozen.close()

    def test_a_batch_applies_all_or_nothing(self):
        g = self.graph
        first, second = g.reserve_node_ids(2)
        (edge,) = g.reserve_edge_ids(1)
        with gl.Batch() as batch:
            batch.add_node(first, 1).add_node(second, 2).add_edge(edge, first, second, 9)
            batch.set_property(Kind.NODE, first, "n", 5).set_property(Kind.EDGE, edge, "w", 0.5)
            batch.set_property(Kind.NODE, second, "ok", True)
            batch.set_property(Kind.NODE, second, "s", "text")
            self.assertEqual(len(batch), 7)
            g.apply(batch)
        self.assertEqual((g.node_count, g.edge_count), (2, 1))
        self.assertEqual(g.get_property(Kind.EDGE, edge, "w"), 0.5)
        self.assertIs(g.get_property(Kind.NODE, second, "ok"), True)
        self.assertEqual(g.get_property(Kind.NODE, second, "s"), "text")

        with gl.Batch() as refused:
            refused.remove_edge(edge).remove_node(first).remove_node(9999)
            with self.assertRaises(gl.NotFoundError) as raised:
                g.apply(refused)
            self.assertEqual(raised.exception.batch_index, 2)
            self.assertIn("batch operation 2", str(raised.exception))
        self.assertEqual((g.node_count, g.edge_count), (2, 1))

        with gl.Batch() as removal:
            g.apply(removal.remove_edge(edge).remove_node(first))
        self.assertEqual((g.node_count, g.edge_count), (1, 0))

    def test_compaction_keeps_every_answer(self):
        g = self.graph
        nodes = chain(g, 20)
        g.remove_node(nodes[0])
        self.assertGreaterEqual(g.compaction_debt(), 0.0)
        g.compact()
        g.add_node(1)
        self.assertEqual(g.node_count, 20)
        self.assertEqual(list(g.traverse(nodes[1])), nodes[1:])
        with g.snapshot() as frozen, self.assertRaises(gl.ReadOnlyError):
            frozen.compact()


class PersistenceTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.path = os.path.join(directory.name, "saved.bin")

    def test_save_and_load_round_trip(self):
        with Graph() as g:
            nodes = chain(g, 5)
            g.set_property(Kind.NODE, nodes[0], "label", "alpha")
            size = g.save(self.path)
        self.assertEqual(size, os.path.getsize(self.path))
        with Graph.load(self.path) as loaded:
            self.assertEqual((loaded.node_count, loaded.edge_count), (5, 4))
            self.assertEqual(loaded.get_property(Kind.NODE, nodes[0], "label"), "alpha")
            self.assertEqual(list(loaded.traverse(nodes[0])), nodes)
            self.assertEqual(loaded.add_node(1), nodes[-1] + 1)

    def test_a_damaged_file_is_refused_with_an_offset(self):
        with Graph() as g:
            chain(g, 5)
            g.save(self.path)
        with open(self.path, "r+b") as handle:
            handle.truncate(os.path.getsize(self.path) // 2)
        with self.assertRaises(gl.CorruptError) as raised:
            Graph.load(self.path)
        self.assertEqual(raised.exception.status, Status.CORRUPT)
        self.assertIsInstance(raised.exception.offset, int)

    def test_a_missing_file_is_an_io_error(self):
        with self.assertRaises(gl.IoError):
            Graph.load(self.path)


class AlgorithmTest(unittest.TestCase):
    def setUp(self):
        self.graph = Graph()
        self.addCleanup(self.graph.close)

    def test_an_empty_graph_has_empty_results(self):
        self.assertEqual(self.graph.pagerank(), {})
        self.assertEqual(self.graph.strongly_connected_components(), ({}, 0))
        self.assertEqual(self.graph.k_hop_count([]), [])

    def test_pagerank(self):
        g = self.graph
        hub = g.add_node(1)
        spokes = [g.add_node(1) for _ in range(4)]
        for spoke in spokes:
            g.add_edge(spoke, hub, 1)
        scores = g.pagerank()
        self.assertAlmostEqual(sum(scores.values()), 1.0, places=4)
        self.assertEqual(max(scores, key=scores.get), hub)
        seeded = g.pagerank(seeds=[spokes[0]], max_iterations=50, tolerance=0.0)
        self.assertGreater(seeded[spokes[0]], seeded[spokes[1]])
        with self.assertRaises(gl.NotFoundError):
            g.pagerank(seeds=[9999])
        with self.assertRaises(gl.InvalidArgumentError):
            g.pagerank(damping=1.5)

    def test_components_and_communities(self):
        g = self.graph
        a, b, c = chain(g, 3)
        g.add_edge(c, a, 10)
        lone = g.add_node(2)
        d = g.add_node(1)
        g.add_edge(c, d, 10)
        strong = g.strongly_connected_components()
        self.assertEqual(strong.count, 3)
        self.assertEqual(strong.labels, {a: a, b: a, c: a, lone: lone, d: d})
        weak = g.weakly_connected_components()
        self.assertEqual(weak.count, 2)
        self.assertEqual(weak.labels[d], a)
        communities = g.label_propagation(max_iterations=20)
        self.assertEqual(set(communities.labels), {a, b, c, lone, d})
        self.assertEqual(communities.count, len(set(communities.labels.values())))
        with gl.Filter(node_tags=[2]) as only:
            self.assertEqual(g.weakly_connected_components(filter=only), ({lone: lone}, 1))

    def test_k_hop_count(self):
        g = self.graph
        nodes = chain(g, 6)
        self.assertEqual(g.k_hop_count([nodes[0], nodes[4]], max_hops=2), [2, 1])
        self.assertEqual(g.k_hop_count([nodes[0]]), [5])
        self.assertEqual(g.k_hop_count([nodes[5]], direction=Direction.REVERSE), [5])
        with self.assertRaises(gl.NotFoundError):
            g.k_hop_count([9999])


class LifetimeTest(unittest.TestCase):
    def test_a_closed_handle_refuses_use_and_closes_twice_safely(self):
        g = Graph()
        g.close()
        g.close()
        self.assertTrue(g.closed)
        with self.assertRaises(gl.ClosedError):
            g.add_node(1)
        with self.assertRaises(gl.ClosedError):
            _ = g.node_count

    def test_an_abandoned_handle_is_released_by_the_collector(self):
        released = []
        g = Graph()
        g._finalizer.detach()
        pointer = g._pointer
        import weakref

        g._finalizer = weakref.finalize(
            g, lambda p: (released.append(p), gl._abi.lib().graph_lite_graph_destroy(p)), pointer
        )
        del g
        gc.collect()
        self.assertEqual(released, [pointer])


if __name__ == "__main__":
    unittest.main()
