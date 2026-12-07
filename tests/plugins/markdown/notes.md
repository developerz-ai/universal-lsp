# Orders service

Runs the nightly export.

## Setup

```bash
install_deps() {
  npm ci
}
install_deps
```

## Usage

```python
def export(day):
    return fetch(day)
```

Notes
-----

A fence in a language nobody serves is skipped:

```cobol
DISPLAY "HI".
```
