/**
 * Preloaded into every `bun test` from the repo root (bunfig.toml). A test run ends without the
 * `exit` event scratch.ts removes its directories on, so this does it when the last test is
 * done, failed ones included. 2,034 directories of one fake lay in a developer's /tmp.
 */
import { afterAll } from 'bun:test';

import { removeRest } from './scratch.ts';

afterAll(removeRest);
