import { describe, expect, it } from 'bun:test';

import { Crew } from './crew.ts';

describe('a crew', () => {
  it('waits for every part, those started by another one too', async () => {
    const ended: string[] = [];
    const crew = new Crew(() => ended.push('stopped'));
    const part = async (name: string, ms: number) => {
      await Bun.sleep(ms);
      ended.push(name);
    };
    crew.start(part('a', 20).then(() => crew.start(part('b', 5))));
    crew.start(part('c', 1));
    await crew.done();
    expect(ended).toEqual(['c', 'a', 'b']);
  });

  it('stops the others at the first failure and throws it once they ended', async () => {
    let over = false;
    let agents = 0;
    const crew = new Crew(() => {
      over = true;
    });
    const agent = async () => {
      agents++;
      while (!over) await Bun.sleep(1);
      await Bun.sleep(10);
      agents--;
      throw new Error('a consequence');
    };
    crew.start(agent());
    crew.start(agent());
    crew.start(Bun.sleep(5).then(() => Promise.reject(new Error('the cause'))));
    // Nobody awaits it yet: a rejection left alone would end the process here.
    await Bun.sleep(40);
    await expect(crew.done()).rejects.toThrow('the cause');
    expect(agents).toBe(0);
  });
});
