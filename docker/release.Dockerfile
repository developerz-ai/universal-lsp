# The published `ulsp` binary and the image that carries it.
#
#   docker build -f docker/release.Dockerfile -t ulsp .                    the image
#   docker build -f docker/release.Dockerfile --target artifact -o out .   out/ulsp + out/ulsp.debug
#
# One recipe for both: the release tarballs (release.yml) and the GHCR image
# (images.yml) ship the same bytes. musl + a fully static link, so the binary
# runs on any distro and in `scratch`. Third-party sources are fetched at
# configure time, pinned by sha256 in third_party/manifest.json, into the CPM cache
# mount below; the binary itself never touches the network.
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
# The release signing public key, compiled into `ulsp update` (engine/CMakeLists.txt).
COPY packaging/minisign.pub packaging/minisign.pub
# The service units `ulsp service install` writes, compiled in (engine/CMakeLists.txt).
COPY packaging/systemd packaging/systemd
COPY packaging/launchd packaging/launchd

# The commit a crash file names (docs/engine/crash-reports.md).
ARG ULSP_COMMIT=unknown

# The pinned third-party archives (cmake/ThirdParty.cmake), cached across builds.
RUN --mount=type=cache,target=/root/.cache/CPM \
    CPM_SOURCE_CACHE=/root/.cache/CPM cmake --preset release-static "-DULSP_COMMIT=$ULSP_COMMIT" \
 && cmake --build --preset release-static

# Split the symbols out, strip the binary, and leave a debuglink so gdb finds
# ulsp.debug beside it. Then prove the stripped binary still runs and is static.
RUN mkdir /out \
 && cp build/release-static/ulsp /out/ulsp \
 && cp -r build/release-static/licenses /out/licenses \
 && objcopy --only-keep-debug /out/ulsp /out/ulsp.debug \
 && strip --strip-all /out/ulsp \
 && objcopy --add-gnu-debuglink=/out/ulsp.debug /out/ulsp \
 && /out/ulsp --version \
 && if readelf -lW /out/ulsp | grep -Eq 'INTERP|DYNAMIC'; then \
      echo "error: /out/ulsp is dynamically linked; the release binary must be static" >&2; exit 1; \
    fi

# `--target artifact -o <dir>`: the binary, its symbols and the third-party
# license notices it must ship with, for the tarballs.
FROM scratch AS artifact
COPY --from=build /out/ulsp /out/ulsp.debug /
COPY --from=build /out/licenses /licenses

FROM scratch
LABEL org.opencontainers.image.title="ulsp" \
      org.opencontainers.image.description="Code intelligence for agents (MCP) and editors (LSP) from one native binary." \
      org.opencontainers.image.vendor="developerz.ai" \
      org.opencontainers.image.url="https://www.developerz.ai" \
      org.opencontainers.image.source="https://github.com/developerz-ai/universal-lsp" \
      org.opencontainers.image.licenses="Apache-2.0"
COPY --from=build /out/ulsp /ulsp
# Alone, MCP over stdio in this process: no daemon to outlive the container. The
# workspace is the working directory: `docker run -i -v "$PWD:/work" -w /work <image>`.
# With arguments, the command line: `docker run ... <image> affected --stdin`.
ENTRYPOINT ["/ulsp"]
CMD ["serve", "--mcp", "--no-daemon"]
