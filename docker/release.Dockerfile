# The published `ulsp` binary and the image that carries it.
#
#   docker build -f docker/release.Dockerfile -t ulsp .                    the image
#   docker build -f docker/release.Dockerfile --target artifact -o out .   out/ulsp + out/ulsp.debug
#
# One recipe for both: the release tarballs (release.yml) and the GHCR image
# (images.yml) ship the same bytes. musl + a fully static link, so the binary
# runs on any distro and in `scratch`. The build reads nothing from the network
# after the toolchain install: every dependency is vendored under third_party/.
#
# Every COPY source below is an input to the image's build hash
# (scripts/release/build-hash.ts reads this file), so list directories, never `.`.
#
# Base images are pinned by digest; the tag is there for the reader.

FROM alpine:3.23@sha256:469c9ea410b9215eaee7976ba6c0639039b444be8e5d638f7abbada189971eb2 AS build

# clang + lld + llvm (llvm-ar, for LTO archives); g++ supplies libstdc++ and the
# static libgcc the link needs; binutils supplies objcopy/strip.
RUN apk add --no-cache binutils clang cmake g++ linux-headers lld llvm musl-dev samurai

ENV CC=clang CXX=clang++ LDFLAGS=-fuse-ld=lld

WORKDIR /src
COPY CMakeLists.txt CMakePresets.json ./
COPY cmake cmake
COPY third_party third_party
COPY graph-lite graph-lite
COPY engine engine
COPY analysis analysis
COPY plugins plugins
COPY daemon daemon
COPY cli cli
# The release signing public key, compiled into `ulsp self-update` (engine/CMakeLists.txt).
COPY packaging/minisign.pub packaging/minisign.pub
# The service units `ulsp service install` writes, compiled in (engine/CMakeLists.txt).
COPY packaging/systemd packaging/systemd
COPY packaging/launchd packaging/launchd

# CPM/FetchContent sources are cached across builds. The release configuration
# fetches nothing today (tests are off, everything else is vendored); the mount
# keeps it that way cheaply if a build-time dependency is ever added.
RUN --mount=type=cache,target=/root/.cache/CPM \
    CPM_SOURCE_CACHE=/root/.cache/CPM cmake --preset release-static \
 && cmake --build --preset release-static

# Split the symbols out, strip the binary, and leave a debuglink so gdb finds
# ulsp.debug beside it. Then prove the stripped binary still runs and is static.
RUN mkdir /out \
 && cp build/release-static/ulsp /out/ulsp \
 && objcopy --only-keep-debug /out/ulsp /out/ulsp.debug \
 && strip --strip-all /out/ulsp \
 && objcopy --add-gnu-debuglink=/out/ulsp.debug /out/ulsp \
 && /out/ulsp --version \
 && if readelf -lW /out/ulsp | grep -Eq 'INTERP|DYNAMIC'; then \
      echo "error: /out/ulsp is dynamically linked; the release binary must be static" >&2; exit 1; \
    fi

# `--target artifact -o <dir>`: the binary and its symbols, for the tarballs.
FROM scratch AS artifact
COPY --from=build /out/ulsp /out/ulsp.debug /

FROM scratch
COPY --from=build /out/ulsp /ulsp
# MCP over stdio, in this process: no daemon to outlive the container. The
# workspace is the working directory: `docker run -i -v "$PWD:/work" -w /work`.
ENTRYPOINT ["/ulsp", "serve", "--mcp", "--no-daemon"]
