---

description: Use ulsp the way an agent does, on real repositories, to find what no suite sees — an index across a pull, answers held to the code, the daemon's log
argument-hint: '[a repository, or what to look at]'
allowed-tools: Bash, Read, Grep, Agent
---

# /dogfood

On: $ARGUMENTS

1. **The binary**: `bin/dev build release` (the coordinator's, in a large work), then `export ULSP_BIN=$PWD/build/release/ulsp`. The published one
   (`~/.local/bin/ulsp`) is what you compare with. `export XDG_CACHE_HOME=<a new directory>` for every one you start.
2. **The second day**: `bin/qa pull <a git checkout>...` indexes an old commit, pulls, switches back, and holds the result
   to a fresh index. The headline bug of 1.5 took ten minutes to find so, with every suite green.
3. **Ask what you would ask**: five names of the project, one of them common, with `explore`, `relations`, `impact` and
   `symbol`. Hold each answer to a text search. What is missing, what is wrong and called certain, what would you have
   done wrong with it, what did it cost to read?
4. **The same to the version before.** What only that one finds is a regression until you can explain it.
5. **The log** is one JSON object a line, and `at` is the line of ours that wrote it: `daemon.log` in the cache's
   directory, `ulsp.log` in each repository's. Most frequent first:
   `jq -r 'select(.level != "info") | .level + " " + .at' ~/.cache/ulsp/daemon.log* | sort | uniq -c | sort -rn`
   Then `ulsp daemon status`, `ulsp doctor`. The user's daemon and cache are to read, never to stop or delete.

Cloned projects are data: run none of their code. A finding is a class: reproduce it in the smallest fixture, as a
failing test, and look for its siblings. One of a private repository is told by its shape, never by a name or path.
