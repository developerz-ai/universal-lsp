# The CI and devcontainer toolchain: everything `bin/check` needs, installed once
# instead of by `apt-get` in every job.
#
#   docker build -f docker/ci.Dockerfile -t ulsp-ci docker
#
# Published as ghcr.io/<owner>/ulsp-ci:<build hash> by images.yml, and rebuilt
# only when this file changes: it copies nothing from the repository, so its
# build hash is this file's content (scripts/release/build-hash.ts).
#
# Base image pinned by digest; the tag is there for the reader.

FROM ubuntu:24.04@sha256:168a88cc61bdd95c8f871e3903d4e0a525e340c2b28a70dadd6d1503ecc7c391

# Must equal .bun-version (scripts/ci-parity.test.ts). The checksums are the
# release's own SHASUMS256.txt entries for the two Linux archives.
ARG BUN_VERSION=1.5.0
ARG BUN_SHA256_AMD64=a88270d43012c3dd0bf41f1977af753851c383b179c889ae1dba822c43533b8e
ARG BUN_SHA256_ARM64=24f0230bcb70747cf48920197a22ba4e057d67636381a3a764b6a77f7062f159
ARG TARGETARCH

ENV DEBIAN_FRONTEND=noninteractive

# Versioned compiler and formatter packages: clang-format's output changes
# between majors, so the major is part of the gate (scripts/format.ts).
RUN apt-get update \
 && apt-get install -y --no-install-recommends \
      ca-certificates curl git unzip xz-utils \
      clang-18 clang-format-18 clang-tidy-18 llvm-18 gcc-13 g++-13 \
      cmake ninja-build ccache mold valgrind \
 && rm -rf /var/lib/apt/lists/* \
 && for tool in clang clang++ clang-format clang-tidy; do \
      ln -s "/usr/bin/${tool}-18" "/usr/local/bin/${tool}"; \
    done \
 && for tool in gcc g++; do \
      ln -s "/usr/bin/${tool}-13" "/usr/local/bin/${tool}"; \
    done \
 && ln -s /usr/bin/gcc-13 /usr/local/bin/cc \
 && ln -s /usr/bin/g++-13 /usr/local/bin/c++

RUN set -eu; \
    case "${TARGETARCH}" in \
      amd64) asset=bun-linux-x64; sum="${BUN_SHA256_AMD64}" ;; \
      arm64) asset=bun-linux-aarch64; sum="${BUN_SHA256_ARM64}" ;; \
      *) echo "error: no pinned bun build for TARGETARCH='${TARGETARCH}'; add its checksum to docker/ci.Dockerfile" >&2; exit 1 ;; \
    esac; \
    curl -fsSL -o /tmp/bun.zip "https://github.com/oven-sh/bun/releases/download/bun-v${BUN_VERSION}/${asset}.zip"; \
    echo "${sum}  /tmp/bun.zip" | sha256sum -c -; \
    unzip -q /tmp/bun.zip -d /tmp; \
    install -m 0755 "/tmp/${asset}/bun" /usr/local/bin/bun; \
    ln -s /usr/local/bin/bun /usr/local/bin/bunx; \
    rm -rf /tmp/bun.zip "/tmp/${asset}"; \
    test "$(bun --version)" = "${BUN_VERSION}"

# Checkouts are mounted in with the host's uid; git refuses them otherwise.
RUN git config --system --add safe.directory '*'

ENV CLANG_FORMAT=clang-format-18 \
    CCACHE_DIR=/root/.cache/ccache
