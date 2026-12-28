---

description: Run the right gate tier, report concisely, fix what fails
allowed-tools: Bash, Read, Edit
---

# /check

`bin/fmt <paths>` and `bin/check --files <paths>` after an edit, `bin/dev parse` after one of C++,
`bin/check --changed` before a push. Stop at the
first failure, fix it, re-run **only** the command it names, then the one it says goes on from there.

Report one line per step: `✓ <label>` or `✗ <label> — <error summary>`.

- Compiler warning → fix the code, never a suppression.
- Guard violation → the message names the fix, never an allowlist entry.
- Test failure → read the assertion before touching anything. A test changes only when
  the behaviour it states is what was asked to change.
