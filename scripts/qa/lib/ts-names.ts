/**
 * What a TypeScript or JavaScript file does with a name at a place: calls it, declares it as a
 * variable or field that holds a function, imports it, or hands it on by an `export { name }`. Read from the compiler's syntax tree, so what is a
 * comment, a string or a type is no question here.
 */
import ts from 'typescript';

export interface TsNames {
  /** Offsets where a name ends that is called, or constructed. */
  called: ReadonlySet<number>;
  /** Offsets where the name of a variable or a field ends that holds a function. */
  functions: ReadonlySet<number>;
  /** Offsets where a name ends that `export { name }` hands on, from a module or this file. */
  exported: ReadonlySet<number>;
  /** Offsets where the name ends that an import binds. */
  imported: ReadonlySet<number>;
}

/** What `(x)`, `x!`, `x as T`, `<T>x` and `x satisfies T` are of. */
function bare(node: ts.Expression): ts.Expression {
  let at = node;
  while (
    ts.isParenthesizedExpression(at) ||
    ts.isNonNullExpression(at) ||
    ts.isAsExpression(at) ||
    ts.isTypeAssertionExpression(at) ||
    ts.isSatisfiesExpression(at)
  )
    at = at.expression;
  return at;
}

export function tsNames(path: string, text: string): TsNames {
  const called = new Set<number>();
  const functions = new Set<number>();
  const exported = new Set<number>();
  const imported = new Set<number>();
  const visit = (node: ts.Node): void => {
    if (ts.isCallExpression(node) || ts.isNewExpression(node)) {
      const callee = bare(node.expression);
      if (ts.isPropertyAccessExpression(callee)) called.add(callee.name.end);
      else if (ts.isIdentifier(callee)) called.add(callee.end);
    } else if (ts.isVariableDeclaration(node) || ts.isPropertyDeclaration(node)) {
      const held = node.initializer && bare(node.initializer);
      if (held && (ts.isArrowFunction(held) || ts.isFunctionExpression(held)))
        functions.add(node.name.end);
    } else if (ts.isExportSpecifier(node) && !node.propertyName) exported.add(node.name.end);
    else if (ts.isImportSpecifier(node) || ts.isImportClause(node) || ts.isNamespaceImport(node)) {
      if (node.name) imported.add(node.name.end);
    }
    ts.forEachChild(node, visit);
  };
  visit(ts.createSourceFile(path, text, ts.ScriptTarget.Latest));
  return { called, functions, exported, imported };
}

/** The offset at which each line of `text` begins. */
export function lineStarts(text: string): number[] {
  const out = [0];
  for (let at = text.indexOf('\n'); at !== -1; at = text.indexOf('\n', at + 1)) out.push(at + 1);
  return out;
}
