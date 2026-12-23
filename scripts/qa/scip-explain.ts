/**
 * `bin/qa scip <repo> --explain`: why the scores are what they are. Ranked causes with
 * examples for the wrong certain edges (scip-edges.ts), the go-to-definition misses and
 * the definitions ulsp lacks. Counts cover everything scored; only examples are cut. Pure.
 */
import type { EdgeScores, Graph, WrongEdge } from './scip-edges.ts';
import { ranked } from './scip-edges.ts';
import { type Answers, answered, type Location, type Truth } from './scip-score.ts';

const key = (l: Location) => `${l.path}:${l.line}:${l.character}`;
const shown = (l: Location) => `${l.path}:${l.line + 1}`;

/** Sampled references answered wrongly or not at all, by the kind of symbol they name. */
export function missedAnswers(answers: Answers, graph: Graph): WrongEdge[] {
  const indexed = new Set([...graph.nodes.values()].map((n) => `${n.path}:${n.line - 1}`));
  return answers.references.flatMap(({ ref, answers: got }) => {
    if (answered({ ref, answers: got })) return [];
    const known = ref.defs.some((d) => indexed.has(`${d.path}:${d.line}`));
    const how =
      got.length === 0 ? 'no answer' : got.length === 1 ? 'wrong answer' : 'wrong guesses';
    return [
      {
        cause: `${how} for a ${ref.kind}; target ${known ? 'indexed' : 'not in our index'}`,
        example: `${shown(ref)} wants ${ref.defs.map(shown).join(' | ')}, got ${got.slice(0, 2).join(', ') || 'nothing'}`,
      },
    ];
  });
}

/** SCIP's definitions that no `documentSymbol` answer names, by kind. */
export function missedDefinitions(truth: Truth, answers: Answers): WrongEdge[] {
  const got = new Set(answers.definitions);
  return truth.definitions
    .filter((d) => !got.has(key(d)))
    .map((d) => ({ cause: `${d.kind} not listed`, example: shown(d) }));
}

export function explain(
  truth: Truth,
  answers: Answers,
  graph: Graph,
  edges: { scores: EdgeScores; wrong: WrongEdge[] },
): string {
  const section = (title: string, rows: WrongEdge[]) => [
    `\n${title} (${rows.length}):`,
    ...ranked(rows).flatMap((c) => [
      `${String(c.count).padStart(6)}  ${c.cause}`,
      ...c.examples.map((e) => `          ${e}`),
    ]),
  ];
  return [
    ...section('Wrong certain edges', edges.wrong),
    ...section('Go-to-definition misses', missedAnswers(answers, graph)),
    ...section('Definitions SCIP has and ulsp does not list', missedDefinitions(truth, answers)),
  ].join('\n');
}
