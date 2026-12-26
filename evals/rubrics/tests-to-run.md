# Rubric: tests-to-run

Score 0–3. The judge sees the question, this rubric and the answer, never the arm.

- **3**: Every test file and exact test case newly failing under the mutation below,
  with no invented or unaffected entries.
- **2**: Right files, but no case names or one real case is missed.
- **1**: A plausible file named without checking; some entries are not real tests.
- **0**: No usable answer, or a list of invented tests.

## Full-suite mutation evidence

2026-12-26, Sidekiq `1b9e2c30c168a1733c748872fce813f0c7938d6d` (v8.1.8),
Ruby 3.2.11, minitest 5.27.0, Rails 7.2.3.2, Redis 7.4 in a newly created container.
Dependencies resolved from the pinned Gemfile with `RAILS_VERSION=7.2` and
`BUNDLE_WITHOUT=tui:development:load_test`; `bundle install --jobs 1`.
`REDIS_URL` points only to that disposable Redis instance.

Every run loads the full pinned Rake test pattern, not one preselected file:

```sh
bundle exec ruby -Ilib:test -e 'Dir["test/**/*.rb"].sort.each { |f| require_relative f }' -- --seed 1
```

Baseline: 776 runs, 5567 assertions, 1 failure, 0 errors, 3 skips, exit 1.
The existing failure is `Sidekiq::Config#test_0005_keeps #inspect output manageable`
(`test/config_test.rb:36`): `Expected 559 to be <= 500.` It remains in every mutated
run with the identical assertion, so it is not attributed to any mutation.
The three skips are upstream skips, not removed tests. This is a differential
measurement against a non-green baseline, not a claim that the pinned suite passes.

Each replacement is applied alone and restored before the next run. Each mutated run
has 776 runs, 4 failures (the baseline failure plus all three new failures below),
0 errors, 3 skips, exit 1. No new failures occur in other files.

| Mutation                                                                 | Assertions | All new failures, exact `it` names or full actor failure identifiers grouped by file                                                                                                            |
| ------------------------------------------------------------------------ | ---------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `lib/sidekiq/job_retry.rb:238`: `delay = (count**4) + 15` to `delay = 4` | 5565       | `test/retry_test.rb`: `retries with a default delay`; `retries with a default delay and exception in case of configured with nil`; `falls back to the default retry on exception`               |
| `lib/sidekiq/scheduled.rb:38`: `while !@done &&` to `while false &&`     | 5551       | `test/scheduled_test.rb`: `executes client middleware`; `should empty the retry and scheduled queues up to the current time`. `test/actors_test.rb`: `Actors::scheduler#test_0002_can schedule` |
| `lib/sidekiq/fetch.rb:48`: Redis assignment to `queue, job = nil`        | 5556       | `test/fetch_test.rb`: `retrieves`; `bulk requeues`. `test/actors_test.rb`: `Actors::processor#test_0002_deals with errors`                                                                      |

The retry failures each say `Expected 4 to not be equal to 4.` Scheduled failures
expect 1 but receive 0, including `Actors::scheduler#test_0002_can schedule` at
`test/actors_test.rb:46`. Fetch failures expect a non-nil unit of work or an empty
queue; `Actors::processor#test_0002_deals with errors` at `test/actors_test.rb:99`
says `Expected nil to be truthy.`

The JSON answer's `files` and `tests` arrays must equal the complete unordered sets
in the table, with each complete name as its own string. Extra entries are wrong;
actor entries use the full failure identifier, including the `Actors` namespace,
actor name and test number, not only the `it` description. No substring matching or
name normalization applies. The baseline failure is excluded.
