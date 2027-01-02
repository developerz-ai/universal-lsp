import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from '../lib/git.ts';
import {
  changelogSection,
  checksumsTable,
  fill,
  productOf,
  ReleaseNotesError,
  renderNotes,
} from './notes.ts';

const SHA_A = 'a'.repeat(64);
const SHA_B = 'b'.repeat(64);
const SUMS = `${SHA_A}  ulsp-linux-x64.tar.gz\n${SHA_B}  install.sh\n`;

// What release-please writes: a linked heading from the second release on, a
// bare one for the first.
const CHANGELOG = [
  '# Changelog',
  '',
  '## [0.2.0](https://github.com/o/r/compare/v0.1.0...v0.2.0) (2027-01-10)',
  '',
  '### Features',
  '',
  '* rename across files ([#90](https://github.com/o/r/issues/90))',
  '',
  '## 0.1.0 (2026-12-08)',
  '',
  '### Bug Fixes',
  '',
  '* first fix',
  '',
  '## 0.0.x: before the first release',
  '',
  '- hand-written history',
  '',
].join('\n');

describe('release notes', () => {
  it('maps each tag shape to its product, and refuses any other', () => {
    expect(productOf('v0.1.0')).toEqual({
      version: '0.1.0',
      changelog: 'docs/changelog/0.1.0.md',
      template: '.github/release-notes/ulsp.md',
    });
    expect(productOf('v1.0.0-rc.1').version).toBe('1.0.0-rc.1');
    expect(productOf('graph-lite-v0.2.0')).toEqual({
      version: '0.2.0',
      changelog: 'graph-lite/CHANGELOG.md',
      template: '.github/release-notes/graph-lite.md',
    });
    for (const tag of ['0.1.0', 'v0.1', 'ulsp-v0.1.0', 'graph-lite-0.2.0', 'v0.1.0 ']) {
      expect(() => productOf(tag)).toThrow(ReleaseNotesError);
    }
  });

  it("extracts exactly one version's section, without its heading", () => {
    expect(changelogSection(CHANGELOG, '0.2.0', 'CHANGELOG.md')).toBe(
      '### Features\n\n* rename across files ([#90](https://github.com/o/r/issues/90))',
    );
    expect(changelogSection(CHANGELOG, '0.1.0', 'CHANGELOG.md')).toBe(
      '### Bug Fixes\n\n* first fix',
    );
  });

  it('does not take 0.1.0 for 0.1.00, 10.1.0 or a longer heading that starts the same', () => {
    const lookalikes = '## 0.1.00 (x)\n\nno\n\n## 10.1.0 (x)\n\nno\n\n## 0.1.0-rc.1 (x)\n\nno\n';
    expect(() => changelogSection(lookalikes, '0.1.0', 'CHANGELOG.md')).toThrow(
      /no "## 0\.1\.0" section/,
    );
    expect(changelogSection(lookalikes, '0.1.0-rc.1', 'CHANGELOG.md')).toBe('no');
    // The dots are literal.
    expect(() => changelogSection('## 0x1y0 (x)\n\nno\n', '0.1.0', 'CHANGELOG.md')).toThrow();
  });

  it('selects the exact linked prerelease heading', () => {
    const changelog =
      '## [0.1.0-rc.10](compare)\n\nnot this\n\n## [0.1.0-rc.1](compare)\n\nnotes\n';
    expect(changelogSection(changelog, '0.1.0-rc.1', 'CHANGELOG.md')).toBe('notes');
  });

  it('matches a literal plus sign in a version', () => {
    const changelog = '## 1.0.0+build\n\nnotes\n';
    expect(changelogSection(changelog, '1.0.0+build', 'CHANGELOG.md')).toBe('notes');
  });

  it('refuses a missing or empty section, naming the file and the fix', () => {
    expect(() => changelogSection(CHANGELOG, '9.9.9', 'graph-lite/CHANGELOG.md')).toThrow(
      /graph-lite\/CHANGELOG\.md has no "## 9\.9\.9" section.*merging the release PR/,
    );
    expect(() => changelogSection('## 1.0.0 (x)\n\n## 0.9.0 (x)\n\nbody\n', '1.0.0', 'f')).toThrow(
      /is empty/,
    );
  });

  it('renders SHA256SUMS as a table in file order, and refuses a malformed line', () => {
    expect(checksumsTable(SUMS)).toBe(
      [
        '| Asset | SHA-256 |',
        '| --- | --- |',
        `| \`ulsp-linux-x64.tar.gz\` | \`${SHA_A}\` |`,
        `| \`install.sh\` | \`${SHA_B}\` |`,
      ].join('\n'),
    );
    expect(checksumsTable(`${SHA_A} *binary-mode.bin\n`)).toContain('`binary-mode.bin`');
    expect(() => checksumsTable('deadbeef  short.tar.gz\n')).toThrow(/not a "<sha256> {2}<file>"/);
    expect(() => checksumsTable('\n')).toThrow(/lists no asset/);
  });

  it('refuses a placeholder nobody supplies', () => {
    expect(fill('{{tag}} and {{tag}}', { tag: 'v1' })).toBe('v1 and v1');
    expect(() => fill('{{tga}}', { tag: 'v1' })).toThrow(/uses \{\{tga\}\}.*one of: tag/);
  });

  it('fills a template with the tag, the version, the changes and the checksums', () => {
    const notes = renderNotes({
      tag: 'v0.2.0',
      template: '{{changelog}}\n\ninstall {{tag}} / {{version}}\n\n{{checksums}}\n',
      changelog: CHANGELOG,
      sums: SUMS,
    });
    expect(notes).toStartWith('### Features\n');
    expect(notes).toContain('install v0.2.0 / 0.2.0');
    expect(notes).toContain(`| \`install.sh\` | \`${SHA_B}\` |`);
    expect(notes).not.toContain('first fix');
  });
});

describe('release-notes templates', () => {
  const read = (path: string) => Bun.file(`${REPO_ROOT}/${path}`).text();

  it('both render completely: no placeholder is left for a reader to see', async () => {
    for (const tag of ['v0.2.0', 'graph-lite-v0.2.0']) {
      const notes = renderNotes({
        tag,
        template: await read(productOf(tag).template),
        changelog: CHANGELOG,
        sums: SUMS,
      });
      expect(notes).not.toMatch(/\{\{|\}\}/);
      expect(notes).toStartWith('### Features\n');
      // Every section a release body owes its reader.
      for (const heading of ['## Verify', '## Checksums']) expect(notes).toContain(heading);
      expect(notes).toContain(`.github/workflows/release.yml@refs/tags/${tag}"`);
      expect(notes).toContain('gh attestation verify');
    }
  });

  it('print the minisign key that is compiled into the binary', async () => {
    const key = (await read('packaging/minisign.pub')).split('\n')[1] as string;
    expect(key).toMatch(/^RW[A-Za-z0-9+/]{54}$/);
    for (const template of [
      '.github/release-notes/ulsp.md',
      '.github/release-notes/graph-lite.md',
    ]) {
      expect(await read(template)).toContain(`minisign -Vm SHA256SUMS -P ${key}\n`);
    }
  });

  it('the engine notes cover every install channel and the upgrade path', async () => {
    const notes = renderNotes({
      tag: 'v0.2.0',
      template: await read('.github/release-notes/ulsp.md'),
      changelog: CHANGELOG,
      sums: SUMS,
    });
    for (const expected of [
      '## Install',
      '## Upgrading',
      'releases/download/v0.2.0/install.sh | sh -s -- --version v0.2.0',
      'releases/download/v0.2.0/install.ps1',
      'npx -y @developerz.ai/ulsp@0.2.0 serve --mcp --no-daemon',
      'releases/download/v0.2.0/ulsp.json',
      'winget install --manifest',
      'ulsp_0.2.0_amd64.deb',
      'ulsp-0.2.0-1.x86_64.rpm',
      'ghcr.io/developerz-ai/ulsp:v0.2.0',
      'ulsp update',
      'ulsp update --rollback',
    ]) {
      expect(notes.replaceAll('\\|', '|')).toContain(expected);
    }
  });

  it('the graph-lite notes name the tarball release.yml packages, and no engine concept', async () => {
    const template = await read('.github/release-notes/graph-lite.md');
    const notes = renderNotes({
      tag: 'graph-lite-v0.2.0',
      template,
      changelog: CHANGELOG,
      sums: SUMS,
    });
    expect(notes).toContain('graph-lite-v0.2.0.tar.gz');
    // The library's release page reads as a standalone product's.
    // (The repository URL is the one place its name appears.)
    expect(template).not.toMatch(/\bulsp\b|language server|\bMCP\b/i);
  });
});
