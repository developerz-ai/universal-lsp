{{changelog}}

## Install

One static binary per platform (`linux-x64`, `linux-arm64`, `darwin-arm64`, `darwin-x64`, `windows-x64`). Nothing else to install; `ulsp serve` never touches the network. An install by script keeps itself up to date from 1.1.0 on, normally checking once a day in a detached updater. `ulsp update --auto off` turns that off.

| Channel        | Command                                                                                                                                  |
| -------------- | ---------------------------------------------------------------------------------------------------------------------------------------- |
| Linux / macOS  | `curl -fsSL https://github.com/developerz-ai/universal-lsp/releases/download/{{tag}}/install.sh \| sh -s -- --version {{tag}}`           |
| Windows        | `& ([scriptblock]::Create((irm https://github.com/developerz-ai/universal-lsp/releases/download/{{tag}}/install.ps1))) -Version {{tag}}` |
| npm / npx      | `npx -y @developerz.ai/ulsp@{{version}} serve --mcp --no-daemon` or `npm i -g @developerz.ai/ulsp@{{version}}`                           |
| Scoop          | `scoop install https://github.com/developerz-ai/universal-lsp/releases/download/{{tag}}/ulsp.json`                                       |
| winget         | `winget install --manifest <dir holding the three DeveloperzAI.ulsp*.yaml assets below>`                                                 |
| Debian, Ubuntu | `sudo apt install ./ulsp_{{version}}_amd64.deb` (or `_arm64`)                                                                            |
| Fedora, RHEL   | `sudo dnf install ./ulsp-{{version}}-1.x86_64.rpm` (or `.aarch64`)                                                                       |
| Container      | `docker run --rm -i --network none -v "$PWD:/work:ro" -w /work ghcr.io/developerz-ai/ulsp:{{tag}}`                                       |

Then register it with your agent or editor: `ulsp install --client claude` (or `codex`, `cursor`, `opencode`, `zed`, `vscode`; `--dry-run` prints the diff). npm and the container are published by later jobs of the same run and can trail this page by a few minutes. Every channel: [distribution.md](https://github.com/developerz-ai/universal-lsp/blob/{{tag}}/docs/engine/distribution.md).

## Upgrading

```bash
ulsp update --check                  # is there a newer release? changes nothing
ulsp update                          # newest stable release
ulsp update --version {{version}}    # exactly this one
ulsp update --rollback               # swap back to the binary it replaced
ulsp update --auto off               # no updates but the ones you ask for
```

An install by script does this by itself from 1.1.0 on: a day after a release, when an agent or an editor connects. `ulsp update --version` keeps it at that one; `install.sh --version` does not.

Upgrading from 0.2.1 or earlier: that binary spells the verb `ulsp self-update` and does not know `ulsp update`, so run `ulsp self-update` once; from then on it is `ulsp update`. The same holds after `ulsp update --rollback` puts a 0.2.1-or-earlier binary back: update it again with `ulsp self-update`.

Every version keeps an index of its own, so the first use after an upgrade indexes each repository again. What stays stable, what changed from 0.x to 1.0, and how to go back or remove everything: [stability.md](https://github.com/developerz-ai/universal-lsp/blob/{{tag}}/docs/engine/stability.md).

`ulsp update` verifies the minisign signature of `SHA256SUMS` against the key compiled into your binary, then the tarball's sha256, then replaces the binary atomically. A binary owned by a package manager (npm, Homebrew, Scoop, winget, deb/rpm) prints the command that upgrades it instead.

## Verify

```bash
base=https://github.com/developerz-ai/universal-lsp/releases/download/{{tag}}
target=linux-x64        # or linux-arm64, darwin-arm64, darwin-x64, windows-x64
curl -fsSLO "$base/ulsp-$target.tar.gz" -O "$base/SHA256SUMS" -O "$base/SHA256SUMS.minisig" -O "$base/SHA256SUMS.sigstore.json"

# 1. The download is intact (macOS: shasum -a 256 --check --ignore-missing).
sha256sum --check --ignore-missing SHA256SUMS

# 2. SHA256SUMS is signed by the release key: the check `ulsp update` makes.
minisign -Vm SHA256SUMS -P RWTT4h6T+2/P1umIsP0FYzdNHNibCOjOfTdOhGl4h0Kx9SFWLoQavYdB

# 3. SHA256SUMS was signed by this repository's release workflow, at this tag.
cosign verify-blob SHA256SUMS \
  --bundle SHA256SUMS.sigstore.json \
  --certificate-oidc-issuer https://token.actions.githubusercontent.com \
  --certificate-identity "https://github.com/developerz-ai/universal-lsp/.github/workflows/release.yml@refs/tags/{{tag}}"

# 4. Build provenance of one asset.
gh attestation verify "ulsp-$target.tar.gz" --repo developerz-ai/universal-lsp
```

`ulsp.cdx.json` is the CycloneDX SBOM of everything compiled into the binary.

## Checksums

{{checksums}}
