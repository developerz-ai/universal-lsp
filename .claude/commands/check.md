---

description: Run the right gate tier, report concisely, fix what fails
allowed-tools: Bash, Read, Edit
---

# /check

`bin/check --files <paths>` after an edit, `bin/check --changed` before a push. The PR's CI adds the
sanitizers, clang-tidy, macOS and Windows; `heavy bin/check` runs all it can of that here, before a
release. Stop at the first failure, fix it, re-run **only** the command it names.

Report one line per step: `✓ <label>` or `✗ <label> — <error summary>`.

- Compiler warning → fix the code, never a suppression.
- Guard violation → the message names the fix, never an allowlist entry.
- Format → `bin/fmt`, `bunx biome check --write <paths>`.
- Test failure → read the assertion before touching anything. A test changes only when
  the behaviour it states is what was asked to change.
