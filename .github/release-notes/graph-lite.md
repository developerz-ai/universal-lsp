{{changelog}}

## Use it

graph-lite ships as sources and its public headers, MIT licensed: compile it into your own build with your own flags. It depends on nothing outside the tarball.

```bash
base=https://github.com/developerz-ai/universal-lsp/releases/download/{{tag}}
curl -fsSLO "$base/graph-lite-v{{version}}.tar.gz" -O "$base/SHA256SUMS"
sha256sum --check --ignore-missing SHA256SUMS      # macOS: shasum -a 256 --check --ignore-missing
tar -xzf graph-lite-v{{version}}.tar.gz
cmake -S graph-lite-v{{version}} -B build/graph-lite -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/graph-lite
```

Or vendor the directory and `add_subdirectory(graph-lite-v{{version}})`. The contract is the C header `graph-lite.h` (C linkage, opaque handles, integer status codes), so C, C++, Ruby, JavaScript, Python, Rust and Go bind the same entry points; `graph-lite.hpp` is header-only C++ ergonomics over it. `GRAPH_LITE_VERSION_STRING` in the header and `graph_lite_version_string()` at run time both report `{{version}}`.

graph-lite is pre-1.0: pin the tag. The changes above name anything that moved in the ABI or the on-disk format.

## Verify

```bash
curl -fsSLO "$base/SHA256SUMS.minisig" -O "$base/SHA256SUMS.sigstore.json"

# SHA256SUMS is signed by the release key.
minisign -Vm SHA256SUMS -P RWTT4h6T+2/P1umIsP0FYzdNHNibCOjOfTdOhGl4h0Kx9SFWLoQavYdB

# SHA256SUMS was signed by this repository's release workflow, at this tag.
cosign verify-blob SHA256SUMS \
  --bundle SHA256SUMS.sigstore.json \
  --certificate-oidc-issuer https://token.actions.githubusercontent.com \
  --certificate-identity "https://github.com/developerz-ai/universal-lsp/.github/workflows/release.yml@refs/tags/{{tag}}"

# Build provenance of the tarball.
gh attestation verify graph-lite-v{{version}}.tar.gz --repo developerz-ai/universal-lsp
```

## Checksums

{{checksums}}
