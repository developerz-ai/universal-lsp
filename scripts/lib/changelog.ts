/**
 * Where it says what changed in ulsp: a file for each version, and CHANGELOG.md, their index.
 * graph-lite has one file for all of its versions: its source archive is released without docs/.
 */
export const INDEX = 'CHANGELOG.md';
export const changesOf = (version: string): string => `docs/changelog/${version}.md`;

/** The index line of a version. */
const lineOf = (version: string, date: string) => `- [${version}](${changesOf(version)}) (${date})`;

/** `index` with `version` before the others. */
export function listed(index: string, version: string, date: string): string {
  const at = index.search(/^- \[/m);
  if (at === -1) throw new Error(`${INDEX} lists no version: a line starts with "- [" there`);
  return `${index.slice(0, at)}${lineOf(version, date)}\n${index.slice(at)}`;
}

/** What release-please is to write to one file (its `Update`), as far as it matters here. */
export interface Written {
  path: string;
  createIfMissing: boolean;
  updater: { updateContent(content: string | undefined): string };
}

/**
 * release-please puts the section of a new version into the one changelog of a product. Of ulsp it goes
 * into the file of that version, word for word, and the index gets a line.
 */
export function byVersion(updates: readonly Written[]): Written[] {
  return updates.flatMap((update) => {
    if (update.path !== INDEX) return [update];
    const fresh = update.updater.updateContent('');
    const head = /^## \[?(\d+\.\d+\.\d+(?:-[\w.]+)?)\]?.*\((\d{4}-\d{2}-\d{2})\)$/m.exec(fresh);
    const [, version, date] = head ?? [];
    if (head === null || version === undefined || date === undefined)
      throw new Error(`no "## X.Y.Z (date)" in what release-please has for ${INDEX}: ${fresh}`);
    const section = `${fresh.slice(head.index).trim()}\n`;
    return [
      {
        path: changesOf(version),
        createIfMissing: true,
        updater: { updateContent: () => section },
      },
      {
        ...update,
        createIfMissing: false,
        updater: { updateContent: (index) => listed(index ?? '', version, date) },
      },
    ];
  });
}
