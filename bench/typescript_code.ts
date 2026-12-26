// TypeScript for the text search in codegraph_bench.ts, read by TypeScript's own parser. Whether `<`
// opens type arguments and `/` a regular expression depends on the whole statement, so no rule about
// the characters around them holds everywhere. 6.0 is the last version whose parser a script can call
// without a second process.
import ts from 'typescript';

export interface Call {
  name: string;
  /** Where the name starts. */
  at: number;
  /** It follows a dot. */
  dot: boolean;
}

/** The code of a file without its comments and the text of its strings, and every call in it. */
export function readTypeScript(text: string, path: string): { code: string; calls: Call[] } {
  const source = ts.createSourceFile(path, text, ts.ScriptTarget.Latest, true);
  const calls: Call[] = [];
  let [code, end] = ['', 0];
  const keep = (node: ts.Node) => {
    const start = node.getStart(source);
    // What stood between two pieces of code keeps its length and its lines: `at` counts on both.
    code += text.slice(end, start).replace(/[^\n]/g, ' ');
    const word = text.slice(start, node.end);
    code += isText(node) ? word.replace(/[^\n]/g, ' ') : word;
    end = node.end;
  };
  const read = (node: ts.Node) => {
    const called = calledBy(node);
    const name = called && nameOf(called);
    if (name) calls.push({ name: name.text, at: name.getStart(source), dot: name !== called });
    const parts = node.getChildren(source).filter((part) => !ts.isJSDoc(part));
    if (parts.length) parts.forEach(read);
    else if (node.end > end) keep(node);
  };
  read(source);
  return { code, calls };
}

/** What a call, a `new`, a tagged template or a decorator calls. A component of a page is no call. */
function calledBy(node: ts.Node): ts.Expression | undefined {
  if (ts.isCallExpression(node) || ts.isNewExpression(node)) return inner(node.expression);
  if (ts.isTaggedTemplateExpression(node)) return inner(node.tag);
  return ts.isDecorator(node) ? inner(node.expression) : undefined;
}

/** What is called in `f!(1)`, `(f)(1)`, `(f as F)(1)` and `(0, f)(1)`. */
function inner(node: ts.Expression): ts.Expression {
  if (ts.isBinaryExpression(node) && node.operatorToken.kind === ts.SyntaxKind.CommaToken)
    return inner(node.right);
  const wrapped =
    ts.isParenthesizedExpression(node) ||
    ts.isNonNullExpression(node) ||
    ts.isAssertionExpression(node) ||
    ts.isSatisfiesExpression(node) ||
    ts.isExpressionWithTypeArguments(node);
  return wrapped ? inner(node.expression) : node;
}

/** The name in `f`, `x.f` and `x['f']`. */
function nameOf(called: ts.Expression): ts.Identifier | ts.StringLiteralLike | undefined {
  if (ts.isIdentifier(called)) return called;
  if (ts.isPropertyAccessExpression(called))
    return ts.isIdentifier(called.name) ? called.name : undefined;
  if (!ts.isElementAccessExpression(called)) return undefined;
  return ts.isStringLiteralLike(called.argumentExpression) ? called.argumentExpression : undefined;
}

/** A piece of a string or of a page, or a regular expression. */
const isText = (node: ts.Node) =>
  ts.isStringLiteralLike(node) ||
  ts.isRegularExpressionLiteral(node) ||
  ts.isTemplateHead(node) ||
  ts.isTemplateMiddleOrTemplateTail(node) ||
  ts.isJsxText(node);
