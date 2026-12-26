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

Verified again on 2026-12-26 at `1b9e2c30c168a1733c748872fce813f0c7938d6d`,
Ruby 3.2.11, minitest 5.25.1, Rails 7.2 and an isolated Redis 7.4 instance.
The unchanged three files passed: 46 runs, 165 assertions, 0 failures, 0 errors.
Each mutation below was applied alone, then restored; command from the checkout:
`bundle exec ruby -Ilib:test test/<name>_test.rb --seed 1`.

| File and mutation                                                                  | Runs | Failures (exact `it` names, each a separate `tests` entry)                                                                                                  |
| ---------------------------------------------------------------------------------- | ---- | ----------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `lib/sidekiq/job_retry.rb:238`, replace `delay = (count**4) + 15` with `delay = 4` | 36   | `retries with a default delay`; `retries with a default delay and exception in case of configured with nil`; `falls back to the default retry on exception` |
| `lib/sidekiq/scheduled.rb:38`, replace `while !@done &&` with `while false &&`     | 6    | `executes client middleware`; `should empty the retry and scheduled queues up to the current time`                                                          |
| `lib/sidekiq/fetch.rb:48`, replace the Redis assignment with `queue, job = nil`    | 4    | `retrieves`; `bulk requeues`                                                                                                                                |

All mutated runs exited 1 with assertion failures and zero errors, not setup failures.
The JSON answer's `file` must match the path, and `tests` must contain each complete
name as its own string. A longer name cannot stand in for a shorter one.
