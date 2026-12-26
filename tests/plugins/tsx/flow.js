/**
 * JavaScript with the types of Flow, as React is written.
 * @flow
 */
import type {Fiber, Lanes} from './types';
import {type Root, schedule} from './root';

export type Work = {
  fiber: Fiber,
  lanes: Lanes,
  callback: null | (() => void),
};

let current: Work | null = null;

export function begin(fiber: Fiber, callback: null | ((work: Work) => void)): Work {
  const work: Work = {fiber, lanes: 0, callback: null};
  current = work;
  if (callback != null) {
    callback(work);
  }
  return work;
}

function mark<A>(root: Root, lanes: Lanes, fn: () => A): A {
  schedule(root, lanes);
  return fn();
}

export function finish(root: Root): boolean {
  const work = current;
  if (work === null) {
    return false;
  }
  mark(root, work.lanes, () => begin(work.fiber, null));
  return true;
}
