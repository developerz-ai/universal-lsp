# Self-containment sandbox (spec §13, ADR 0003; plan 101 slice 22).
#
# A stock runtime image: libc + libstdc++ to load the already-built binaries, and
# nothing else — no compiler, no git, no curl. `bin/qa sandbox` runs it with
# `--network none`, the source tree mounted read-only, and asserts those tools are
# absent before running anything. A test that passes here cannot depend on a
# toolchain, a git binary or the network at runtime.
#
# Pinned by digest: a moving base would change what "absent" means under us.
FROM ubuntu:24.04@sha256:168a88cc61bdd95c8f871e3903d4e0a525e340c2b28a70dadd6d1503ecc7c391

# Unprivileged, like an agent sandbox: writes outside /tmp and the scratch mount fail.
USER 65534:65534
WORKDIR /tmp
