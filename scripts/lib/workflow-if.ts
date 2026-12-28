/**
 * What GitHub makes of a workflow's `if` and of a `${{ }}` in a string, for the tests that ask
 * which jobs of a run do a thing. The operators and functions our workflows use, no others: an
 * unknown one throws. Test support.
 */

/** `{ matrix: { cache: 'asan' } }`: what the names in an expression stand for. */
export type Context = Record<string, unknown>;

/** A name nothing is known of is empty, as GitHub has it. */
const lookup = (context: Context, name: string): unknown =>
  name
    .split('.')
    .reduce<unknown>((at, key) => (at as Record<string, unknown> | undefined)?.[key], context) ??
  '';

/** The value of `expression`, written with or without its `${{ }}`. */
export function evaluate(expression: string, context: Context, cancelled = false): unknown {
  const functions = {
    always: () => true,
    cancelled: () => cancelled,
    contains: (text: string, part: string) => text.includes(part),
    startsWith: (text: string, start: string) => text.startsWith(start),
  };
  const js = expression
    .trim()
    .replace(/^\$\{\{|\}\}$/g, '')
    .replace(/'[^']*'|\b[a-z]\w*(?:\.[\w-]+)+/g, (word) =>
      JSON.stringify(word.startsWith("'") ? word.slice(1, -1) : lookup(context, word)),
    )
    .replace(/([=!])=/g, '$1==');
  return new Function(...Object.keys(functions), `return (${js});`)(...Object.values(functions));
}

/** Whether a job or step with this `if` runs. None: it does. */
export const holds = (condition: string | undefined, context: Context, cancelled = false) =>
  condition === undefined || Boolean(evaluate(condition, context, cancelled));

/** `text` with each `${{ }}` in it filled in. */
export const filledIn = (text: string, context: Context) =>
  text.replace(/\$\{\{.*?\}\}/g, (expression) => String(evaluate(expression, context)));
