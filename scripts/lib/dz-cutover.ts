export const CUTOVER_DOC = 'docs/engine/dz-cutover.md';

export function cutoverRows(doc: string): Map<number, string> {
  const section = doc.split(/^## /m).find((s) => s.startsWith('Contract'));
  const rows = new Map<number, string>();
  for (const line of (section ?? '').split('\n')) {
    const m = /^\|\s*(\d+)\s*\|(.*)\|\s*$/.exec(line);
    if (m) rows.set(Number(m[1]), m[2] as string);
  }
  return rows;
}

export function referencesIn(item: number, text: string) {
  return [...text.matchAll(/`([^`\n]+)`/g)].flatMap(([, token]) => {
    if (!token) return [];
    const separator = token.indexOf('::');
    if (separator >= 0)
      return [{ item, path: token.slice(0, separator), name: token.slice(separator + 2) }];
    return /^[\w./-]+\.(?:cpp|ts|yml|md|txt)$/.test(token)
      ? [{ item, path: token, name: undefined }]
      : [];
  });
}
