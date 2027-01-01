# The published `ulsp` binary for Linux.
#
#   docker build -f docker/release.Dockerfile -o out .     out/ulsp, out/ulsp.debug, out/licenses
#
# release-build.yml packs it into the release's tarballs, and docker/image.Dockerfile makes the
# container image of those. musl + a fully static link, so the binary
# runs on any distro and in `scratch`. Third-party sources are fetched at
# configure time, pinned by sha256 in third_party/manifest.json, into the CPM cache
# mount below; the binary itself never touches the network.
#
# The build context is .dockerignore's list, and that is every COPY source below
# (scripts/release/build-hash.test.ts): list directories, never `.`.
#
# Base images are pinned by digest; the tag is there for the reader.

# For the look at the profile, below. The version of .bun-version (scripts/release/profile-fit.test.ts).
FROM oven/bun:1.5.0-alpine@sha256:7e147893b5d516a55e86dddb9e2613c9ff255533f43d88ae870f5fc86e897645 AS bun

FROM alpine:3.23@sha256:469c9ea410b9215eaee7976ba6c0639039b444be8e5d638f7abbada189971eb2 AS build

# clang + lld + llvm (llvm-ar, for LTO archives; llvm-profdata); compiler-rt is what a binary that
# counts links; g++ supplies libstdc++ and the static libgcc the link needs; binutils supplies
# objcopy/strip. mimalloc is for the compiler and the linker themselves, below ("insecure": without
# the guard pages, in a container that is thrown away): musl's has one lock for all threads, and the
# link runs one on every core.
RUN apk add --no-cache binutils clang cmake compiler-rt g++ linux-headers lld llvm mimalloc2-insecure \
    musl-dev samurai

# Functions that came out the same, the copies of templates above all, are in the binary once;
# `safe`: not those whose address somebody takes.
ENV CC=clang CXX=clang++ LDFLAGS="-fuse-ld=lld -Wl,--icf=safe"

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
# `generate`: the binary that writes a profile (docs/engine/releasing.md#the-profile).
ARG ULSP_PROFILE=use

# The pinned third-party archives (cmake/ThirdParty.cmake), cached across builds. Nothing of the
# preloaded allocator is in what comes out: the binary is the same bytes without it.
RUN --mount=type=cache,target=/root/.cache/CPM \
    CPM_SOURCE_CACHE=/root/.cache/CPM cmake --preset release-static "-DULSP_COMMIT=$ULSP_COMMIT" \
      "-DULSP_PROFILE=$ULSP_PROFILE" \
 && LD_PRELOAD=/usr/lib/libmimalloc-insecure.so.2 cmake --build --preset release-static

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

# Does the profile still fit? Red where it does not, so that no release is a sixth slower unseen. It
# compiles some files again, the third-party ones from where they were. The binary that counts was
# given no profile.
COPY --from=bun /usr/local/bin/bun /usr/local/bin/bun
COPY scripts/lib/cli.ts scripts/lib/cmd.ts scripts/lib/compile-commands.ts scripts/lib/log.ts scripts/lib/
COPY scripts/release/profile-fit.ts scripts/release/
RUN --mount=type=cache,target=/root/.cache/CPM \
    if [ "$ULSP_PROFILE" = use ]; then bun run scripts/release/profile-fit.ts build/release-static; fi

# The binary, its symbols and the third-party license notices it must ship with, for the tarballs.
FROM scratch
COPY --from=build /out/ulsp /out/ulsp.debug /
COPY --from=build /out/licenses /licenses
