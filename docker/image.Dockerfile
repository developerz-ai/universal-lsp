# The container image of a release: the static binary, and nothing compiled here.
#
# The build context holds one directory per CPU, as docker names it: `amd64/ulsp`, `arm64/ulsp`.
# scripts/release/image.ts lays them out from the release's own tarballs, so the image and the
# tarball hold the same bytes, and compares the two in what the registry serves. Beside them
# `root/`, the directories of the image, with their modes. By hand:
#
#   docker build -f docker/release.Dockerfile -o out/amd64 .      out/amd64/ulsp (arm64 on ARM)
#   mkdir -p out/root && mkdir -m 1777 out/root/cache
#   docker build -f docker/image.Dockerfile -t ulsp out && docker/smoke.sh ulsp

FROM scratch
ARG TARGETARCH
LABEL org.opencontainers.image.title="ulsp" \
      org.opencontainers.image.description="Code intelligence for agents (MCP) and editors (LSP) from one native binary." \
      org.opencontainers.image.vendor="developerz.ai" \
      org.opencontainers.image.url="https://www.developerz.ai" \
      org.opencontainers.image.source="https://github.com/developerz-ai/universal-lsp" \
      org.opencontainers.image.licenses="Apache-2.0"
COPY ${TARGETARCH}/ulsp /ulsp
# The index of a container nobody gave a volume. Anyone may write there, as in /tmp: whoever runs
# this with `--user` owns nothing in it, and a new volume mounted there takes that mode.
COPY root /
ENV XDG_CACHE_HOME=/cache
# Alone, MCP over stdio in this process: no daemon to outlive the container. The
# workspace is the working directory: `docker run -i -v "$PWD:/work" -w /work <image>`.
# With arguments, the command line: `docker run ... <image> affected --stdin`.
ENTRYPOINT ["/ulsp"]
CMD ["serve", "--mcp", "--no-daemon"]
