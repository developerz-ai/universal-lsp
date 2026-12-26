---

description: Pull the failing CI job, reproduce it locally with the scoped command, fix, push
argument-hint: '[PR number]'
allowed-tools: Bash, Read, Edit
---

# /fix-ci

1. `bin/pr ci <N>`: each failed job and why. `--full '<job>'` prints a whole log. A run without a
   pull request: `gh run view <id> --log-failed`.
2. Reproduce it here first; a fix pushed on a guess costs a whole run to test:

   | Job                 | Local                                                       |
   | ------------------- | ----------------------------------------------------------- |
   | Format + guards     | `bin/check --files <paths>`                                 |
   | Script tests        | `bun test scripts/<file>.test.ts`                           |
   | Build + test        | `bin/dev test '^<the failing suite>\.'`                     |
   | ASan + UBSan (I/N)  | `bin/dev asan '^<the failing suite>\.'`                     |
   | Release build smoke | `bin/dev build release && bun run scripts/grammar-smoke.ts` |
   | clang-tidy          | `bin/dev tidy --changed --enforced`                         |

3. Name the cause, and why the local check missed it. Fix it and every sibling,
   `bin/check --changed`, push once. If CI and `scripts/lib/gate.ts` disagree, that is the bug:
   change both, and `bun test scripts/` holds them together.

A flaky job is a defect with an owner: find why it fails now and then, never re-run it to green,
never `continue-on-error`.
