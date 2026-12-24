/**
 * What `adjusted` certain-edge precision (scip-edges.ts) allows scip-clang alone. Each
 * rule is decided for one edge from the source text and SCIP's own records, never from
 * the target being plausible or the only one of its name:
 *   - `unseen`: every use of the name is in an #if branch holding no SCIP occurrence at
 *     all, so it was not compiled. Such an edge is not judged.
 *   - `own_class`: the source writes a class's own name inside that class's body, which
 *     C++ declares there (the injected class name), and SCIP records nothing at it. A
 *     macro's argument is no such use: what the macro makes of it is not in the source.
 *   - `using`: SCIP names the using-declaration it went through, the declaration read in
 *     the source leads to the target, and SCIP's own reference at that name says so too.
 *     The signature hash must agree, so the overload is proven too. The source leaves out
 *     an inline namespace (`using fmt::file` for `fmt/v11/file#`): SCIP's reference has it.
 * Beside them, `macroBody`: every use of the name is in the text of a `#define`. scip-clang
 * records what is in there where the macro is expanded, so mostly nothing for one that is
 * never used: of fmt's 832 names of macros in such text, 268. No rule: an edge it does not
 * confirm is counted, and wrong in `adjusted`.
 */
import type { TruthRef } from './scip-score.ts';
import type { GraphEdge, GraphNode, Occ, ScipText } from './scip-text.ts';

export interface CxxEdge {
  edge: GraphEdge;
  from: GraphNode;
  to: GraphNode;
  /** The target's plain name, without scopes and template arguments. */
  name: string;
  /** The symbols SCIP defines at the target. */
  target: ReadonlySet<string>;
  /** The references inside `from`. */
  refs: readonly Occ[];
}

/** Whether scip-clang named these symbols: the rules here hold for no other indexer. */
export const isCxx = (symbols: ReadonlySet<string>) =>
  symbols.size > 0 && [...symbols].every((s) => s.startsWith('cxx '));

/** `formatter<std::tm, Char>::format` is `formatter::format`; `operator<` stays whole. */
export function withoutArguments(name: string): string {
  const cut = name.replace(/(?<!operator)<[^<>]*>/g, '');
  return cut === name ? name : withoutArguments(cut);
}

/** The last name in a symbol of scip-clang's; a macro's symbol has only its place. */
const symbolName = (symbol: string) =>
  /(?:`([^`]+)`|([\w$~]+))(?:\([^)]*\)\.|[#./:])$/.exec(symbol)?.slice(1).find(Boolean);

/** Whether the source writes the name of the referenced symbol where the reference is. */
export function writtenAt(ref: TruthRef, scip: ScipText): boolean {
  const here = scip.wordAt(ref);
  if (here === undefined) return false;
  return ref.symbol.endsWith('!')
    ? ref.defs.some((d) => scip.wordAt(d) === here)
    : symbolName(ref.symbol) === here;
}

const LITERALS = /\/\*[\s\S]*?\*\/|\/\/[^\n]*|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'/g;

/** One file without its comments and literals, every line and column kept. */
interface Code {
  lines: string[];
  /** Lines in an #if branch SCIP has no occurrence in. */
  unseen: Set<number>;
  /** Lines of a #define, continued ones too. */
  defines: Set<number>;
}

function defineLines(lines: readonly string[]): Set<number> {
  const out = new Set<number>();
  let on = false;
  for (const [i, line] of lines.entries()) {
    on ||= /^\s*#\s*define\b/.test(line);
    if (on) out.add(i);
    on &&= line.endsWith('\\');
  }
  return out;
}

function unseenLines(lines: readonly string[], occs: readonly Occ[]): Set<number> {
  const seen = new Set(occs.map((o) => o.line));
  const before = [0]; // before[i]: the seen lines above line i
  for (let i = 0; i < lines.length; i++) before.push((before[i] as number) + (seen.has(i) ? 1 : 0));
  // Unseen branches nest: where they start and end is counted, and each line marked once.
  const depth = new Array<number>(lines.length + 1).fill(0);
  const open: number[] = [];
  const close = (from: number, to: number) => {
    if (before[to] !== before[from + 1]) return;
    (depth[from + 1] as number)++;
    (depth[to] as number)--;
  };
  for (const [i, line] of lines.entries()) {
    const directive = /^\s*#\s*(if|el|endif)/.exec(line)?.[1];
    if (!directive) continue;
    if (directive !== 'if') {
      const start = open.pop();
      if (start !== undefined) close(start, i);
    }
    if (directive !== 'endif') open.push(i);
  }
  const unseen = new Set<number>();
  let around = 0;
  for (let i = 0; i < lines.length; i++) {
    around += depth[i] as number;
    if (around > 0) unseen.add(i);
  }
  return unseen;
}

/** The classes of one file, in order of their first lines. */
interface Classes {
  nodes: GraphNode[];
  /** For each, the last one before it that ends after it does; -1 when none. */
  longer: number[];
}

function classesOf(nodes: GraphNode[]): Classes {
  nodes.sort((a, b) => a.line - b.line);
  const longer: number[] = [];
  for (const [i, n] of nodes.entries()) {
    let j = i - 1;
    while (j >= 0 && (nodes[j] as GraphNode).end_line <= n.end_line) j = longer[j] as number;
    longer.push(j);
  }
  return { nodes, longer };
}

const literal = (s: string) => s.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');

/** A built-in type, whose functional cast (`bool(x)`, `unsigned(x)`) looks like a call. */
const BUILTIN_TYPE =
  /^(?:bool|char|char8_t|char16_t|char32_t|wchar_t|short|int|long|signed|unsigned|float|double|void|auto)$/;

/** Keywords whose parentheses are syntax, not a call with a droppable argument. */
const KEYWORD =
  /^(?:sizeof|alignof|typeid|decltype|noexcept|if|for|while|switch|catch|return|static_assert)$/;

/** Words that start a statement, so a call after one is not a declaration. */
const STATEMENT = /^(?:return|throw|else|do|break|continue|goto|case|co_return|co_await|co_yield)$/;

/**
 * Whether the text before a name leaves it inside the parentheses of a macro, whose argument
 * need not be a type, nor even be read: one the source defines (`macros`), a name in capitals,
 * or one called where a statement starts (which a constructor's is too: it stays wrong when
 * nothing but the name is in it) or inside an expression, where no declaration can be
 * (`x = ignore(C)`, `return drop(1, C)`). The argument need not stand alone either:
 * `ignore(C + 1)`, `drop(C * 2, 1)` and `ignore(1 + C)` drop it just as much. A callee
 * declared as a function is no macro: its argument is read (`functions`).
 */
function macroArgument(
  before: string,
  after: string,
  macros: ReadonlySet<string>,
  functions: ReadonlySet<string>,
): boolean {
  let depth = 0;
  for (let i = before.length - 1; i >= 0; i--) {
    if (before[i] === ')') depth++;
    if (before[i] !== '(' || depth-- > 0) continue;
    depth = 0;
    const callee = /(?:^|[^\w])(\w+)\s*$/.exec(before.slice(0, i))?.[1];
    if (!callee || BUILTIN_TYPE.test(callee)) continue; // `bool(sizeof(C))` casts, no macro
    if (macros.has(callee)) return true;
    if (/^[A-Z_][A-Z0-9_]*$/.test(callee) && /[A-Z].*[A-Z]/.test(callee)) return true;
    if (functions.has(callee) || KEYWORD.test(callee)) continue;
    const head = before.slice(0, i);
    // A call after a control-flow condition starts a statement too: `if (x) ignore(C + 1)`.
    const starts =
      /(?:^|[;{}])\s*\w+\s*$/.test(head) ||
      /\b(?:if|for|while|switch|catch)\s*\([^)]*\)\s*\w+\s*$/.test(head);
    const operand =
      /(?:[=(,!?]|&&|\|\||\breturn)\s*\w+\s*$/.test(head) ||
      new RegExp(`\\b(?:${STATEMENT.source.slice(1, -1)})\\s+\\w+\\s*$`).test(head);
    const alone = /[(,]\s*$/.test(before) && /^\s*[,)]/.test(after);
    if ((starts || operand) && alone) return true;
    // A lower-case, undefined callee is a macro whose argument need not be read; the class
    // name may be anywhere in a compound argument (`ignore(C + 1)`, `drop(C * 2, 1)`).
    // Uppercase names stay on the `alone` path: a constructor's own name is no macro.
    if (/^[a-z]\w*$/.test(callee) && (starts || operand)) return true;
  }
  return false;
}

/** Words that may stand before a type's name; after any other, the name is a declaration. */
const BEFORE_TYPE =
  /(?:^|[^\w\s>*&.~:]|\b(?:const|volatile|static|virtual|inline|constexpr|return|new|friend|mutable))\s*$/;

export class CxxRules {
  private readonly code = new Map<string, Code>();
  private readonly classes: Map<string, Classes>;
  private defined: ReadonlySet<string> | undefined;
  private called: ReadonlySet<string> | undefined;

  constructor(
    nodes: Iterable<GraphNode>,
    private readonly scip: ScipText,
  ) {
    const byPath = new Map<string, GraphNode[]>();
    for (const n of nodes) {
      if (n.kind !== 'class' && n.kind !== 'struct') continue;
      const list = byPath.get(n.path);
      if (list) list.push(n);
      else byPath.set(n.path, [n]);
    }
    this.classes = new Map([...byPath].map(([path, list]) => [path, classesOf(list)]));
  }

  /** The function-like macros of every file SCIP indexed. */
  private macros(): ReadonlySet<string> {
    if (!this.defined) {
      const names = new Set<string>();
      for (const path of this.scip.byPath.keys())
        for (const line of this.scip.lines(path)) {
          const name = /^\s*#\s*define\s+(\w+)\(/.exec(line)?.[1];
          if (name) names.add(name);
        }
      this.defined = names;
    }
    return this.defined;
  }

  /** Functions declared in the indexed source: their calls read their arguments. */
  private functions(): ReadonlySet<string> {
    if (!this.called) {
      const names = new Set<string>();
      for (const path of this.scip.byPath.keys())
        for (const line of this.scip.lines(path)) {
          // A function declaration (`int ignore(int);`) reads its argument; so does an
          // object macro (`#define ignore 0`), which cannot be called with one at all.
          // A statement (`return drop(1, C);`) also fits the declaration shape, and its
          // callee must stay undefined: only a real type may lead a declaration.
          const declaration =
            /^\s*([\w:<>,*&~]+(?:\s+[\w:<>,*&~]+)*)\s+(\w+)\s*\([^)]*\)\s*[;{]/.exec(line);
          const declared = declaration?.[2];
          if (declared && !STATEMENT.test(declaration[1] as string)) names.add(declared);
          const objectMacro = /^\s*#\s*define\s+(\w+)(?!\s*\()/.exec(line)?.[1];
          if (objectMacro) names.add(objectMacro);
        }
      this.called = names;
    }
    return this.called;
  }

  /** The classes around the lines of `inner` and inside those of `outer`, both included. */
  private *between(inner: GraphNode, outer: GraphNode): Generator<GraphNode> {
    const { nodes, longer } = this.classes.get(inner.path) ?? { nodes: [], longer: [] };
    let [i, high] = [0, nodes.length]; // past the last class that starts at or above `inner`
    while (i < high) {
      const mid = (i + high) >> 1;
      if ((nodes[mid] as GraphNode).line <= inner.line) i = mid + 1;
      else high = mid;
    }
    i--;
    while (i >= 0) {
      const c = nodes[i] as GraphNode;
      if (c.line < outer.line) return;
      if (c.end_line >= inner.end_line) {
        if (c.end_line <= outer.end_line) yield c;
        i--;
      } else i = longer[i] as number; // those skipped end before this one, so before `inner`
    }
  }

  /** Whether a class around `node` is a template, a full specialisation (`template <>`) not. */
  inTemplate(node: GraphNode): boolean {
    const file: GraphNode = { ...node, line: 0, end_line: Number.POSITIVE_INFINITY };
    const { lines } = this.codeOf(node.path);
    for (const c of this.between(node, file)) {
      let first = c.line - 1; // up to where the statement before it ends
      while (first > 0 && !/[;{}:]\s*$|^\s*(?:#|$)/.test(lines[first - 1] ?? '')) first--;
      const head = lines.slice(first, c.line).join(' ').split('{', 1)[0] ?? '';
      if (/\btemplate\s*<\s*[^>\s]/.test(head)) return true;
    }
    return false;
  }

  private codeOf(path: string): Code {
    let code = this.code.get(path);
    if (!code) {
      const lines = this.scip
        .lines(path)
        .join('\n')
        .replace(LITERALS, (m) => m.replace(/[^\n]/g, ' '))
        .split('\n');
      const unseen = unseenLines(lines, this.scip.byPath.get(path) ?? []);
      code = { lines, unseen, defines: defineLines(lines) };
      this.code.set(path, code);
    }
    return code;
  }

  /** Every use of the name in the source lies in a branch SCIP never saw. */
  unseen(e: CxxEdge): boolean {
    return this.usedOnlyIn(this.codeOf(e.from.path).unseen, e);
  }

  /** Every use of the name in the source lies in the text of a macro. */
  macroBody(e: CxxEdge): boolean {
    return this.usedOnlyIn(this.codeOf(e.from.path).defines, e);
  }

  private usedOnlyIn(those: ReadonlySet<number>, { from, to, name }: CxxEdge): boolean {
    const { lines } = this.codeOf(from.path);
    const word = new RegExp(`(?<![\\w~])${literal(name)}(?!\\w)`);
    const [first, end] = from.kind === 'file' ? [0, lines.length] : [from.line - 1, from.end_line];
    let uses = 0;
    for (let i = first; i < end; i++) {
      if (!word.test(lines[i] ?? '') || (from.path === to.path && i === to.line - 1)) continue;
      if (!those.has(i)) return false;
      uses++;
    }
    return uses > 0;
  }

  /** The source writes the name of the class it is in, as a type, inside that class's body. */
  ownClass({ edge, from, to, name, target }: CxxEdge): boolean {
    const within = (inner: GraphNode, outer: GraphNode) =>
      outer.line <= inner.line && inner.end_line <= outer.end_line;
    if (edge.kind !== 'references' || to.kind !== 'class') return false;
    if (from.path !== to.path || from.kind === 'file' || !within(from, to)) return false;
    const { lines, unseen } = this.codeOf(from.path);
    const word = new RegExp(`(?<!\\w)${literal(name)}(?!\\w)`, 'g');
    // A class between the two that says the name in its head is, or derives from, another.
    for (const c of this.between(from, to)) {
      if (c.id === to.id) continue;
      for (let i = c.line - 1; i < c.end_line; i++) {
        const [head = '', body] = (lines[i] ?? '').split('{', 2);
        if (head.search(word) >= 0) return false;
        if (body !== undefined) break;
      }
    }
    let body = to.line - 1;
    while (body < to.end_line && !lines[body]?.includes('{')) body++;
    for (let i = Math.max(from.line - 1, body); i < from.end_line; i++) {
      if (unseen.has(i)) continue; // not compiled: no evidence of what is
      const line = lines[i] ?? '';
      const open = i === body ? line.indexOf('{') : -1;
      for (const m of line.matchAll(word)) {
        if (m.index <= open || !BEFORE_TYPE.test(line.slice(0, m.index))) continue;
        const after = line.slice(m.index + name.length);
        if (/^\s*[(=]/.test(after)) continue;
        let before = line.slice(0, m.index); // and the lines its statement began on
        for (let j = i - 1; j >= to.line - 1 && !/[;{}]/.test(before); j--)
          before = `${lines[j]}\n${before}`;
        if (macroArgument(before, after, this.macros(), this.functions())) continue;
        if (!this.another(from.path, i, m.index, name, target)) return true;
      }
    }
    return false;
  }

  /** Whether SCIP records some other symbol at this very place. */
  private another(
    path: string,
    line: number,
    column: number,
    name: string,
    target: ReadonlySet<string>,
  ): boolean {
    const rest = (this.scip.lines(path)[line] ?? '').slice(column);
    return this.scip
      .onLine(path, line)
      .some((o) => o.rest === rest && o.text === name && !target.has(o.symbol));
  }

  /** SCIP names a using-declaration that, followed in the source, declares the target. */
  using({ name, target, refs }: CxxEdge): boolean {
    return refs.some((r) => {
      if (r.text !== name) return false;
      const all = this.scip.defs.get(r.symbol) ?? [];
      const here = all.filter((d) => d.path === r.path);
      const defs = here.length > 0 ? here : all;
      return defs.length > 0 && defs.every((d) => target.has(this.declared(d, name) ?? ''));
    });
  }

  /**
   * The symbol the using-declaration at `d` names: its qualifier, looked up outwards. The
   * source alone cannot say which namespaces are declared by then, so SCIP has to record a
   * reference to that symbol at `d` too, which also tells `d` from its neighbours.
   */
  private declared(d: Occ, name: string): string | null {
    const line = this.codeOf(d.path).lines[d.line] ?? '';
    const using = new RegExp(`^\\s*using\\s+(::)?((?:\\w+::)+)${literal(name)}\\s*;`).exec(line);
    const symbol = new RegExp(`^(cxx \\S+ \\S+ \\S+ )((?:\\w+/)*)(${literal(name)}\\W.*)$`).exec(
      d.symbol,
    );
    if (!using || !symbol) return null;
    const [, head, scope, last] = symbol as unknown as [string, string, string, string];
    const inner = (using[2] as string).replaceAll('::', '/');
    const scopes = using[1] ? [] : scope.split('/').slice(0, -1);
    for (let n = scopes.length; n >= 0; n--) {
      const namespace = `${head}${scopes
        .slice(0, n)
        .map((s) => `${s}/`)
        .join('')}${inner}`;
      if (!this.scip.defs.has(namespace)) continue;
      const named = this.scip.onLine(d.path, d.line).find((o) => {
        if (o.def || o.rest !== d.rest) return false;
        if (!o.symbol.startsWith(namespace) || !o.symbol.endsWith(last)) return false;
        return /^(?:\w+\/)*$/.test(o.symbol.slice(namespace.length, -last.length));
      });
      return named?.symbol ?? null;
    }
    return null;
  }
}
