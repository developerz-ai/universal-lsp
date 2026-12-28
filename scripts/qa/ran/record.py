"""`python3 <this file> tests/runtests.py ...`: runs Django's tests, and writes the functions of
RAN_ROOT that each test file ran, each once, to files in RAN_LOG. Python 3.12 or later.

What runs while the test modules are imported, all of them before the first test, is no test's."""

import json
import multiprocessing
import os
import runpy
import sys
import unittest
import uuid

ROOT = os.environ["RAN_ROOT"] + "/"
LOG = os.environ["RAN_LOG"]
WATCH = sys.monitoring
current = None
ran = []


def started(code, _offset):
    if current is not None and code.co_filename.startswith(ROOT):
        ran.append((code.co_filename[len(ROOT):], code.co_firstlineno, code.co_name))
    return WATCH.DISABLE  # until the next file: restart_events


def flush():
    global ran
    if current is None or not ran:
        return
    with open(os.path.join(LOG, uuid.uuid4().hex + ".json"), "w") as out:
        json.dump({"test": current, "ran": ran}, out)
    ran = []


def switch(test):
    global current
    path = sys.modules[type(test).__module__].__file__
    path = path[len(ROOT):] if path.startswith(ROOT) else None
    if path != current:
        flush()
        current = path
        WATCH.restart_events()


set_up = unittest.TestSuite._handleClassSetUp
run = unittest.TestCase.run


def watched_set_up(self, test, result):
    switch(test)
    return set_up(self, test, result)


def watched_run(self, result=None):
    switch(self)
    try:
        return run(self, result)
    finally:
        flush()  # a worker of the test runner is killed, and not told to end


unittest.TestSuite._handleClassSetUp = watched_set_up
unittest.TestCase.run = watched_run
WATCH.use_tool_id(WATCH.PROFILER_ID, "ran")
WATCH.register_callback(WATCH.PROFILER_ID, WATCH.events.PY_START, started)
WATCH.set_events(WATCH.PROFILER_ID, WATCH.events.PY_START)
# The workers have to watch too, and Django 5.1 knows no other start method that would do.
multiprocessing.set_start_method("fork")
sys.argv = sys.argv[1:]
sys.path.insert(0, os.path.dirname(os.path.abspath(sys.argv[0])))
runpy.run_path(sys.argv[0], run_name="__main__")
