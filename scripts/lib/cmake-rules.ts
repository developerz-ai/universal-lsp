/**
 * What a CMakeLists.txt says about HOW code is built, without the list of what is: adding a
 * source or a suite is the commonest edit there is, and it changes no flag, no option and
 * nothing one platform alone reads.
 *
 * Left out, outside every block (`if`, `foreach`, `function`, `macro`): comments, blank space,
 * the names of sources, and whole `ulsp_add_test(...)` calls. Inside a block all of it counts:
 * what `if(WIN32)` lists is exactly what one platform alone builds.
 */

/** A word of a CMake file: a comment, a quoted or bracket argument, a parenthesis, or a name. */
const WORD =
  /#\[(=*)\[[\s\S]*?\]\1\]|#[^\n]*|"(?:[^"\\]|\\[\s\S])*"|\[(=*)\[[\s\S]*?\]\2\]|[()]|[^\s()"#]+/g;
const SOURCE = /^[\w./-]+\.(?:c|cc|cpp|h|hpp)$/;
const OPENS = /^(?:if|foreach|while|function|macro)$/i;
const CLOSES = /^end(?:if|foreach|while|function|macro)$/i;

export function buildRules(text: string): string {
  const words = [...text.matchAll(WORD)].map(([word]) => word).filter((word) => word[0] !== '#');
  const kept: string[] = [];
  let blocks = 0;
  for (let i = 0; i < words.length; i++) {
    const word = words[i] as string;
    const calls = words[i + 1] === '(';
    if (calls && OPENS.test(word)) blocks++;
    else if (calls && CLOSES.test(word)) blocks--;
    else if (blocks === 0 && calls && word === 'ulsp_add_test') {
      let depth = 0;
      do {
        i++;
        if (words[i] === '(') depth++;
        if (words[i] === ')') depth--;
      } while (depth > 0 && i < words.length);
      continue;
    } else if (blocks === 0 && SOURCE.test(word)) continue;
    kept.push(word);
  }
  return kept.join(' ');
}
