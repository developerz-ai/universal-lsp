"""Handle lifetime and library loading, observed at the native boundary.

Run with GRAPH_LITE_LIBRARY set to the built library:
    GRAPH_LITE_LIBRARY=/path/to/libgraph-lite.so python3 -m unittest discover -s tests
"""

import contextlib
import gc
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest

import graph_lite as gl
from graph_lite import Graph, _abi, _walks


@contextlib.contextmanager
def spied(name, replacement=None):
    """Records every call of one bound entry point; the real one still runs
    unless ``replacement`` stands in for it."""
    library = gl._abi.lib()
    original = getattr(library, name)
    calls = []

    def spy(*arguments):
        calls.append(arguments)
        return (replacement or original)(*arguments)

    setattr(library, name, spy)
    try:
        yield calls
    finally:
        setattr(library, name, original)


class LifetimeTest(unittest.TestCase):
    def test_a_closed_handle_refuses_use_and_closes_twice_safely(self):
        with spied("graph_lite_graph_destroy") as released:
            g = Graph()
            g.close()
            g.close()
        self.assertEqual(len(released), 1)
        self.assertTrue(g.closed)
        with self.assertRaises(gl.ClosedError):
            g.add_node(1)
        with self.assertRaises(gl.ClosedError):
            _ = g.node_count

    def test_an_abandoned_handle_is_released_once_by_the_collector(self):
        with spied("graph_lite_graph_destroy") as released:
            g = Graph()
            pointer = g._lease.pointer
            del g
            gc.collect()
        self.assertEqual(released, [(pointer,)])

    def test_close_waits_for_a_call_in_flight_on_another_thread(self):
        started, finish = threading.Event(), threading.Event()

        def blocked(_pointer):
            started.set()
            finish.wait(30)
            return 7

        g = Graph()
        pointer = g._lease.pointer
        answers = []
        with spied("graph_lite_graph_destroy") as released:
            with spied("graph_lite_node_count", blocked):
                reader = threading.Thread(target=lambda: answers.append(g.node_count))
                reader.start()
                self.assertTrue(started.wait(30))
                g.close()
                self.assertTrue(g.closed)
                self.assertEqual(released, [], "released under a call still using it")
                with self.assertRaises(gl.ClosedError):
                    g.add_node(1)
                finish.set()
                reader.join(30)
            self.assertEqual(answers, [7])
            self.assertEqual(released, [(pointer,)])

    def test_a_filter_in_use_is_kept_alive_too(self):
        started, finish = threading.Event(), threading.Event()

        def blocked(*_arguments):
            started.set()
            finish.wait(30)
            return gl.Status.NOT_FOUND

        with Graph() as g, spied("graph_lite_filter_destroy") as released:
            only = gl.Filter(node_tags=[1])
            with spied("graph_lite_traversal_open_filtered", blocked):
                errors = []

                def walk():
                    try:
                        g.traverse(1, filter=only)
                    except gl.NotFoundError as error:
                        errors.append(error)

                reader = threading.Thread(target=walk)
                reader.start()
                self.assertTrue(started.wait(30))
                only.close()
                self.assertEqual(released, [])
                finish.set()
                reader.join(30)
            self.assertEqual(len(errors), 1)
            self.assertEqual(len(released), 1)


class OwnershipTest(unittest.TestCase):
    def test_a_traversal_cannot_be_made_from_a_pointer(self):
        with Graph() as g, spied("graph_lite_traversal_destroy") as released:
            node = g.add_node(1)
            walk = g.traverse(node)
            pointer = walk._lease.pointer
            with self.assertRaises(TypeError):
                gl.Traversal(pointer)
            with self.assertRaises(TypeError):
                gl.Traversal()
            walk.close()
            self.assertEqual(released, [(pointer,)])

    def test_only_a_handle_of_the_right_kind_is_marshalled_as_a_pointer(self):
        with Graph() as g, gl.Batch() as batch, gl.Filter() as only:
            node = g.add_node(1)
            with spied("graph_lite_batch_apply") as applies:
                for wrong in (node, only, None, "batch", g):
                    with self.assertRaises(TypeError):
                        g.apply(wrong)
                self.assertEqual(applies, [])
                g.apply(batch)
                self.assertEqual(len(applies), 1)
            for wrong in (node, batch, "filter"):
                with self.assertRaises(TypeError):
                    g.traverse(node, filter=wrong)
                with self.assertRaises(TypeError):
                    g.shortest_path(node, node, filter=wrong)
                with self.assertRaises(TypeError):
                    g.pagerank(filter=wrong)
                with self.assertRaises(TypeError):
                    g.weakly_connected_components(filter=wrong)
                with self.assertRaises(TypeError):
                    g.k_hop_count([node], filter=wrong)
            with self.assertRaises(TypeError):
                gl.Cursor(g._lease.pointer, gl.CursorKind.NODES)
            with gl.Filter() as wrong:
                opened = []
                real_call = _walks.call
                _walks.call = lambda name, *args: opened.append(name) or real_call(name, *args)
                try:
                    with self.assertRaises(TypeError):
                        gl.Cursor(wrong, gl.CursorKind.NODES)
                finally:
                    _walks.call = real_call
            self.assertEqual(opened, [], "a Filter reached the native cursor open")


@unittest.skipUnless(hasattr(os, "fork"), "fork is POSIX")
class ForkTest(unittest.TestCase):
    def test_a_child_forked_while_the_load_lock_is_held_can_take_it(self):
        with _abi._load_lock:
            pid = os.fork()
            if pid == 0:  # the child: one thread, the lock must be free
                os._exit(0 if _abi._load_lock.acquire(blocking=False) else 1)
        _, status = os.waitpid(pid, 0)
        self.assertEqual(os.waitstatus_to_exitcode(status), 0, "the child inherited a held lock")


class SizeQueryTest(unittest.TestCase):
    def test_a_result_is_filled_from_the_buffers_without_a_list_per_array(self):
        import tracemalloc

        with Graph() as g:
            for _ in range(20000):
                g.add_node(1)
            tracemalloc.start()
            before = tracemalloc.get_traced_memory()[0]
            ranks = g.pagerank(max_iterations=1)
            _, peak = tracemalloc.get_traced_memory()
            after = tracemalloc.get_traced_memory()[0]
            tracemalloc.stop()
        self.assertEqual(len(ranks), 20000)
        # What stays is the dict; the peak above it is the two ctypes buffers
        # (12 bytes a node). Two extra 20000-element lists would add ~8 bytes a
        # node of pointers plus the boxed values, several times this margin.
        self.assertLess(peak - after, 20000 * 16 + 65536, f"peak {peak}, kept {after - before}")


    def test_result_buffers_are_sized_for_the_admitted_nodes(self):
        with Graph() as g, gl.Filter(node_tags=[2]) as only:
            for _ in range(50):
                g.add_node(1)
            lone = g.add_node(2)
            with spied("graph_lite_wcc") as calls:
                self.assertEqual(g.weakly_connected_components(filter=only), ({lone: lone}, 1))
            self.assertEqual([arguments[4] for arguments in calls], [0, 1])
            with spied("graph_lite_pagerank") as calls:
                self.assertEqual(list(g.pagerank(filter=only)), [lone])
            self.assertEqual([arguments[9] for arguments in calls], [0, 1])


class LibraryLoadingTest(unittest.TestCase):
    def test_the_bound_library_cannot_be_replaced(self):
        bound = gl._abi._library_path
        self.assertIs(gl.load_library(bound), gl._abi.lib())
        with tempfile.TemporaryDirectory() as directory:
            other = os.path.join(directory, "libgraph-lite-other.so")
            shutil.copy(bound, other)
            with Graph() as g:
                with self.assertRaises(gl.LibraryLoadError) as raised:
                    gl.load_library(other)
                self.assertIn(bound, str(raised.exception))
                self.assertIn(os.path.realpath(other), str(raised.exception))
                self.assertEqual(g.add_node(1), 1)

    def test_a_default_named_library_in_the_working_directory_is_not_loaded(self):
        bound = gl._abi._library_path
        with tempfile.TemporaryDirectory() as directory:
            planted = os.path.join(directory, gl._abi._default_name())
            shutil.copy(bound, planted)
            result = self._run_in(directory, (
                "import graph_lite as gl\n"
                "try:\n"
                "    gl.version()\n"
                "except gl.LibraryLoadError as error:\n"
                "    print('refused', error)\n"
                "print('bound', gl._abi._library_path)\n"
            ), without_env=True)  # fmt: skip
            self.assertNotIn(os.path.realpath(directory), result.stdout)
            self.assertNotIn(directory, result.stdout)
            self.assertIn("bound", result.stdout)
            # The same file IS loaded when it is named explicitly.
            explicit = self._run_in(directory, (
                "import graph_lite as gl\n"
                f"gl.load_library({gl._abi._default_name()!r})\n"
                "print('bound', gl._abi._library_path)\n"
            ), without_env=True)  # fmt: skip
            self.assertIn(os.path.realpath(planted), explicit.stdout)

    def test_two_first_loads_of_different_builds_cannot_both_win(self):
        bound = gl._abi._library_path
        with tempfile.TemporaryDirectory() as directory:
            other = os.path.join(directory, "libgraph-lite-other.so")
            shutil.copy(bound, other)
            result = self._run_in(directory, (
                "import ctypes, threading\n"
                "import graph_lite as gl\n"
                "real, first_inside, second_done = ctypes.CDLL, threading.Event(), threading.Event()\n"
                "def slow(target):\n"
                "    if not first_inside.is_set():\n"
                "        first_inside.set()\n"
                "        second_done.wait(1.0)  # serialized: the second cannot finish meanwhile\n"
                "    return real(target)\n"
                "ctypes.CDLL = slow\n"
                "outcome = {}\n"
                "def load(name, path):\n"
                "    try:\n"
                "        gl.load_library(path); outcome[name] = 'bound'\n"
                "    except gl.LibraryLoadError:\n"
                "        outcome[name] = 'refused'\n"
                f"first = threading.Thread(target=load, args=('first', {bound!r}))\n"
                "first.start(); first_inside.wait(30)\n"
                f"load('second', {other!r}); second_done.set(); first.join(30)\n"
                "print(outcome['first'], outcome['second'])\n"
            ))  # fmt: skip
            self.assertEqual(result.stdout.strip(), "bound refused")

    def _run_in(self, directory, script, *, without_env=False):
        package = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        environment = {**os.environ, "PYTHONPATH": package, "PYTHONDONTWRITEBYTECODE": "1"}
        if without_env:
            environment.pop(gl.LIBRARY_ENV, None)
        return subprocess.run(
            [sys.executable, "-c", script], capture_output=True, text=True, check=True,
            cwd=directory, env=environment,
        )  # fmt: skip

    def test_a_missing_library_names_the_fix(self):
        script = (
            "import graph_lite as gl\n"
            "try:\n"
            "    gl.load_library('/nonexistent/libgraph-lite.so')\n"
            "except gl.LibraryLoadError as error:\n"
            "    print(error)\n"
        )
        result = subprocess.run(
            [sys.executable, "-c", script], capture_output=True, text=True, check=True,
            cwd=os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
        )  # fmt: skip
        self.assertIn("/nonexistent/libgraph-lite.so", result.stdout)
        self.assertIn("GRAPH_LITE_LIBRARY", result.stdout)


if __name__ == "__main__":
    unittest.main()
