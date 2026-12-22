import { describe, expect, it } from 'bun:test';

import { type Graph, onlyEverInto } from './branch-base.ts';

/** A pull request as GitHub lists it among those from a branch. */
const from = (number: number, base = 'main', retargeted = 0, repository: number | null = 1) => ({
  number,
  baseRefName: base,
  headRepository: repository === null ? null : { databaseId: repository },
  timelineItems: { filteredCount: retargeted },
});
const pull = { number: 7, branch: 'feat/a', repository: 1, base: 'main' };
const ask = (nodes: ReturnType<typeof from>[], totalCount = nodes.length) =>
  onlyEverInto(
    async () => ({ data: { repository: { pullRequests: { totalCount, nodes } } } }),
    'o/r',
    pull,
  );

describe('a branch whose runs were all over one base', () => {
  it('has gone into that one alone, in one pull request or several', async () => {
    expect(await ask([from(7)])).toBe(true);
    expect(await ask([from(3), from(7)])).toBe(true);
    // A fork's branch of the same name: its runs are told apart by their repository.
    expect(await ask([from(7), from(8, 'other', 0, 2), from(9, 'other', 0, null)])).toBe(true);
  });

  it('is not one that another pull request, closed or open, took into another base', async () => {
    expect(await ask([from(7), from(8, 'other')])).toBe(false);
  });

  it('is not one whose pull request changed its base: earlier runs were over the first', async () => {
    expect(await ask([from(7, 'main', 1)])).toBe(false);
    expect(await ask([from(3, 'main', 1), from(7)])).toBe(false);
  });

  it('is not one GitHub does not list whole, or without the pull request that asks', async () => {
    expect(await ask([from(7)], 101)).toBe(false);
    expect(await ask([])).toBe(false);
    expect(await ask([from(3)])).toBe(false);
  });

  it('is asked for by its repository and name', async () => {
    const asked: Array<Record<string, string>> = [];
    const graph: Graph = async (_, variables) => {
      asked.push(variables);
      return { data: { repository: { pullRequests: { totalCount: 1, nodes: [from(7)] } } } };
    };
    await onlyEverInto(graph, 'o/r', pull);
    expect(asked).toEqual([{ owner: 'o', name: 'r', branch: 'feat/a' }]);
  });
});
