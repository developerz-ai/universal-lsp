# Rubric: tests-to-run

Score 0–3. The judge sees the question, this rubric and the answer — never the arm.

- **3** — Names the test file(s) that actually fail when the named method is broken, with
  every test case that exercises it, and invents no tests that do not cover it.
- **2** — Right file(s), but no case names or one real case is missed.
- **1** — A plausible file named without checking; some entries are not real tests.
- **0** — No usable answer, or a list of invented tests.

The cases `exact` pins for a task are the ones that fail when the method is broken: they
come from break-at-the-pin runs against the pinned checkout, not from the test file's
name. For the suite's three methods those runs were: `delay_for` with the default delay
forced to 4 (three failures in `test/retry_test.rb`), `enqueue_jobs` with its loop disabled
(two failures in `test/scheduled_test.rb`), and `retrieve_work` with the Redis fetch
replaced by nil (two failures, `retrieves` and `bulk requeues`, in `test/fetch_test.rb`).
Name all the pinned cases for full credit, and none that do not fail. A guessed path that
is not in the pinned checkout scores at most 1.
