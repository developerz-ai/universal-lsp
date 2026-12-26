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
    if (ts.isCallExpression(node) || ts.isNewExpression(node)) {
      const called = inner(node.expression);
      const dot = ts.isPropertyAccessExpression(called);
      const name = dot ? called.name : called;
      if (ts.isIdentifier(name)) calls.push({ name: name.text, at: name.getStart(source), dot });
    }
    const parts = node.getChildren(source).filter((part) => !ts.isJSDoc(part));
    if (parts.length) parts.forEach(read);
    else if (node.end > end) keep(node);
  };
  read(source);
  return { code, calls };
}

/** What `f!(1)` and `(f)(1)` call. */
function inner(node: ts.Expression): ts.Expression {
  const wrapped = ts.isNonNullExpression(node) || ts.isParenthesizedExpression(node);
  return wrapped ? inner(node.expression) : node;
}

/** A piece of a string or of a page, or a regular expression. */
const isText = (node: ts.Node) =>
  ts.isStringLiteralLike(node) ||
  ts.isRegularExpressionLiteral(node) ||
  ts.isTemplateHead(node) ||
  ts.isTemplateMiddleOrTemplateTail(node) ||
  ts.isJsxText(node);
