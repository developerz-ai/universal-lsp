// `node <this file>` in a copy of hono: each named function of src/ says that it ran, and the setup
// file of its tests writes, for each test file, which did, to a file of its own in RAN_LOG.
import { appendFileSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createRequire } from 'node:module';
import { join } from 'node:path';

const root = process.cwd();
const ts = createRequire(join(root, 'package.json'))('typescript');

/** The name a function goes by, as the node that holds it; none for one that has no name. */
const nameOf = (fn) => {
  if (ts.isConstructorDeclaration(fn)) return undefined;
  if (fn.name) return fn.name;
  const p = fn.parent;
  const holds =
    ts.isVariableDeclaration(p) || ts.isPropertyDeclaration(p) || ts.isPropertyAssignment(p);
  return holds && p.initializer === fn ? p.name : undefined;
};

const sources = readdirSync(join(root, 'src'), { recursive: true })
  .filter((f) => /\.tsx?$/.test(f) && !/\.(test|spec|d)\.tsx?$/.test(f))
  .map((f) => join('src', f));
for (const path of sources) {
  let text = readFileSync(join(root, path), 'utf8');
  const file = ts.createSourceFile(path, text, ts.ScriptTarget.Latest, true);
  const marks = [];
  const visit = (node) => {
    const name = ts.isFunctionLike(node) && node.body && nameOf(node);
    if (name) {
      const line = file.getLineAndCharacterOfPosition(name.getStart()).line + 1;
      const place = JSON.stringify([path, line, name.getText()]);
      const ran = `globalThis.__ran?.add(${JSON.stringify(place)})`;
      const [start, end] = [node.body.getStart(), node.body.getEnd()];
      // `(x) => x.id` gives what it gave: the value of `(a, b)` is that of b.
      if (ts.isBlock(node.body)) marks.push([start + 1, `${ran};`]);
      else marks.push([start, `(${ran}, `], [end, ')']);
    }
    ts.forEachChild(node, visit);
  };
  visit(file);
  for (const [at, mark] of marks.sort((a, b) => b[0] - a[0]))
    text = text.slice(0, at) + mark + text.slice(at);
  writeFileSync(join(root, path), text);
}
appendFileSync(
  join(root, '.vitest.config/setup-vitest.ts'),
  `
import { writeFileSync as writeRan } from 'node:fs'
import { randomUUID as ranId } from 'node:crypto'
import { afterAll as afterRan, expect as inRan } from 'vitest'
globalThis.__ran = new Set()
afterRan(() =>
  writeRan(
    \`\${process.env.RAN_LOG}/\${ranId()}.json\`,
    JSON.stringify({
      test: inRan.getState().testPath.slice(process.env.RAN_ROOT.length + 1),
      ran: [...globalThis.__ran].map((place) => JSON.parse(place)),
    })
  )
)
`,
);
