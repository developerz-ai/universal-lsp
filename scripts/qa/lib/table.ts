/** Markdown tables: what the terminal shows and what a PR body pastes, one renderer. */

export type Cell = string | number | boolean | null | undefined;

export function cell(v: Cell): string {
  if (v === null || v === undefined) return '—';
  if (typeof v === 'boolean') return v ? 'yes' : 'no';
  if (typeof v === 'number') return Number.isInteger(v) ? String(v) : v.toFixed(2);
  return v.replaceAll('|', '\\|').replaceAll('\n', ' ');
}

export function markdownTable(headers: string[], rows: Cell[][]): string {
  const body = rows.map((r) => r.map(cell));
  for (const r of body) {
    if (r.length !== headers.length) {
      throw new Error(`table row has ${r.length} cells, header has ${headers.length}`);
    }
  }
  const widths = headers.map((h, i) => Math.max(h.length, ...body.map((r) => (r[i] ?? '').length)));
  const line = (cs: string[]) => `| ${cs.map((c, i) => c.padEnd(widths[i] ?? 0)).join(' | ')} |`;
  return [line(headers), line(widths.map((w) => '-'.repeat(w))), ...body.map(line)].join('\n');
}

/** `1234` → `1.23 s`, `12` → `12 ms`. */
export function ms(v: number | null | undefined): string {
  if (v === null || v === undefined) return '—';
  return v >= 1000 ? `${(v / 1000).toFixed(2)} s` : `${Math.round(v)} ms`;
}

/** KiB → `412 MiB`. */
export function mib(kib: number | null | undefined): string {
  if (kib === null || kib === undefined) return '—';
  return `${Math.round(kib / 1024)} MiB`;
}
