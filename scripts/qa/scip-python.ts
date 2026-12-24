/**
 * What `adjusted` certain-edge precision (scip-edges.ts) allows scip-python alone:
 * `own_attribute`. `self.side = side` in a method both defines `side` and writes it.
 * scip-python records the definition, and no reference beside it, so it never confirms the
 * write. The write is right when SCIP itself says what the edge says: the very symbol the
 * target is has its definition inside the source, at an assignment through `self`, in a
 * method of the class that has the attribute. Only `writes`: that a method reads what it
 * defines SCIP does record. Another class's attribute of the name, a base's, or one another
 * method defines has its definition elsewhere, and counts wrong as before.
 */
import type { GraphEdge, GraphNode, ScipText } from './scip-text.ts';

/** The class of a method's own symbol (`…/C#m().`) or of an attribute's (`…/C#side.`), or null. */
const classOf = (symbol: string) =>
  /^(scip-python .*#)(?:`[^`]+`|\w+)(?:\(\+?\d*\))?\.$/.exec(symbol)?.[1] ?? null;

export function ownAttribute({
  edge,
  from,
  to,
  target,
  scip,
}: {
  edge: GraphEdge;
  from: GraphNode;
  to: GraphNode;
  target: ReadonlySet<string>;
  scip: ScipText;
}): boolean {
  if (edge.kind !== 'writes' || from.kind === 'file') return false;
  const classes = new Set([...scip.symbolsOf(from)].map(classOf));
  return scip.inside(from).some((o) => {
    if (!o.def || !target.has(o.symbol) || o.path !== to.path || o.line !== to.line - 1)
      return false;
    const cls = classOf(o.symbol);
    const line = scip.lines(o.path)[o.line] ?? '';
    const before = line.slice(0, line.length - o.rest.length);
    return cls !== null && classes.has(cls) && /(?<![\w.])self\s*\.\s*$/.test(before);
  });
}
