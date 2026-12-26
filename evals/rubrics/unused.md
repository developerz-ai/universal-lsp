# Rubric: unused

Score 0–3. The judge sees the question, this rubric and the answer — never the arm.

- **3** — A definite, positive verdict ("used" or "unused"), backed by the caller lines
  found (or by the searched names and the absence of callers), with paths for the evidence.
  "Unused" followed by a caller line, or "used" with only the definition, is not full credit.
- **2** — Right verdict, but the evidence is thin or a caller line is missing.
- **1** — Right verdict with no evidence, or a hedged answer ("probably unused") that
  does not commit.
- **0** — Wrong verdict, evasive, or no answer.

If the method does not exist in the pinned checkout, saying so with the search evidence
is full credit; inventing a caller or a method is not.

For sidekiq, return a JSON object with a dedicated `verdict` field (`used`, `unused`,
or `nonexistent`), a `callers` array of complete `path:line` strings, and `evidence`.
The exact checks compare the verdict independently of the caller evidence: the words
"not used" do not count as an affirmative `used` verdict.
Caller arrays must equal the complete unordered set, with no invented entries.
For `mystery_helper`, require an empty caller array and a string `evidence` naming
the searched method and `lib/sidekiq/processor.rb`; a path in another field is not evidence.
