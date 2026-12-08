import { describe, expect, it } from 'bun:test';

import { verdict } from './ci-passed.ts';

const done = (conclusion: string) => ({ status: 'completed', conclusion });
const running = { status: 'in_progress', conclusion: null };

describe('release CI verdict', () => {
  it('passes on any success, a re-run after a flake included', () => {
    expect(verdict([done('success')])).toBe('passed');
    expect(verdict([done('failure'), done('success')])).toBe('passed');
  });

  it('waits while CI has not registered or is still running', () => {
    expect(verdict([])).toBe('pending');
    expect(verdict([running])).toBe('pending');
    expect(verdict([done('failure'), running])).toBe('pending');
  });

  it('fails only when every run finished without success', () => {
    expect(verdict([done('failure')])).toBe('failed');
    expect(verdict([done('cancelled'), done('timed_out')])).toBe('failed');
  });
});
