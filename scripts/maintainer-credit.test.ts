import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from './lib/git.ts';

/** Every place that says who maintains the project says it with one spelling and one URL. */
const NAME = 'developerz.ai';
const URL = 'https://www.developerz.ai';

const CREDITS: Record<string, string[]> = {
  'README.md': [`[${NAME}](${URL})`],
  'SECURITY.md': [`[${NAME}](${URL})`],
  'CONTRIBUTING.md': [`[${NAME}](${URL})`],
  'packages/npm/ulsp/README.md': [`[${NAME}](${URL})`],
  'packaging/nfpm/nfpm.yaml': [`maintainer: ${NAME} (${URL})`, `vendor: ${NAME}\n`],
  'packaging/winget/DeveloperzAI.ulsp.locale.en-US.yaml.tmpl': [
    `Publisher: ${NAME}\n`,
    `PublisherUrl: ${URL}\n`,
  ],
  'docker/release.Dockerfile': [`image.vendor="${NAME}"`, `image.url="${URL}"`],
};

describe('maintainer credit', () => {
  for (const [path, lines] of Object.entries(CREDITS)) {
    it(path, async () => {
      const text = await Bun.file(`${REPO_ROOT}/${path}`).text();
      for (const line of lines) expect(text).toContain(line);
    });
  }

  for (const path of ['packages/npm/ulsp/package.json', 'bindings/javascript/package.json']) {
    it(path, async () => {
      const manifest = await Bun.file(`${REPO_ROOT}/${path}`).json();
      expect(manifest.author).toEqual({ name: NAME, url: URL });
    });
  }
});
