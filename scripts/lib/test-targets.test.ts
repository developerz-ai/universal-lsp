import { describe, expect, it } from 'bun:test';
import { Glob } from 'bun';
import { REPO_ROOT } from './git.ts';
import { languageParams } from './suites.ts';
import { alternativesOf, type Suite, selectTargets, testNames } from './test-targets.ts';

const params = { generators: ['builtin_ids'], names: ['python', 'c_sharp'] };
const suite = (target: string, ...sources: string[]): Suite => ({ target, sources, golden: false });
const DIR = suite('engine_private_dir_test', 'TEST(PrivateDir, RefusesASymlink) {}\n');
const POOL = suite('engine_pool_test', 'TEST_F(Pool, Stops) {}\n', 'TEST(Pool,\n     Starts) {}\n');
const CLIENTS = suite(
  'engine_lsp_replay_test',
  'TEST_P(LspReplay, Answers) {}\n' +
    'INSTANTIATE_TEST_SUITE_P(Clients, LspReplay, testing::Values("vs-code", "helix"),\n  name);\n',
);
const LANGUAGES = suite(
  'analysis_language_registry_test',
  'TEST_P(Queries, Compile) {}\nINSTANTIATE_TEST_SUITE_P(Every, Queries, ::testing::ValuesIn(builtin_ids()));\n',
);
const all = [DIR, POOL, CLIENTS, LANGUAGES];
const pick = (regex: string, suites = all, plain: string[] = ['engine_cli_smoke.version']) =>
  selectTargets(regex, suites, plain, params);
const targets = (...suites: Suite[]) => ({
  kind: 'targets' as const,
  targets: suites.map((s) => s.target).sort(),
});

describe('alternativesOf', () => {
  it('reads each branch of a regex as a regex of its own', () => {
    for (const [regex, branches] of [
      ['Pool', ['Pool']],
      ['Pool|PrivateDir', ['Pool', 'PrivateDir']],
      ['^(engine_a|engine_b)\\.', ['^(engine_a)\\.', '^(engine_b)\\.']],
      // The first group that has any: what is behind it is the same for each.
      ['^(a|b)(\\.|_NOT_BUILT$)', ['^(a)(\\.|_NOT_BUILT$)', '^(b)(\\.|_NOT_BUILT$)']],
      ['a(b(c|d)|e)', ['a(b(c|d))', 'a(e)']],
      ['a[|(]b\\|c|d', ['a[|(]b\\|c', 'd']],
      ['^engine_', ['^engine_']],
    ] as const)
      expect({ regex, branches: alternativesOf(regex) }).toEqual({
        regex,
        branches: [...branches],
      });
  });
});

describe('selectTargets', () => {
  it('names the branch that selects nothing, though the others do', () => {
    expect(pick('Pool|PrivatDir')).toEqual({ kind: 'none', regex: 'PrivatDir' });
    expect(pick('^(engine_pool_test|engine_pol_test)\\.')).toEqual({
      kind: 'none',
      regex: '^(engine_pol_test)\\.',
    });
    expect(pick('Pool|PrivateDir')).toEqual(targets(DIR, POOL));
  });

  it('builds the suites whose target, suite or test name matches', () => {
    expect(pick('private_dir')).toEqual(targets(DIR));
    expect(pick('^engine_pool_test\\.')).toEqual(targets(POOL));
    expect(pick('Pool\\.Starts$')).toEqual(targets(POOL));
    expect(pick('PrivateDir|Stops')).toEqual(targets(DIR, POOL));
    expect(pick('engine_[pl]')).toEqual(targets(DIR, POOL, CLIENTS));
  });

  it('matches a parameterised test by its value, as written and as a name generator bends it', () => {
    expect(pick('/helix$')).toEqual(targets(CLIENTS));
    expect(pick('vscode')).toEqual(targets(CLIENTS));
    expect(pick('Clients/LspReplay.Answers/1')).toEqual(targets(CLIENTS));
    expect(pick('c_sharp')).toEqual(targets(LANGUAGES));
  });

  it('spells a combination as its name generator does, and nothing it cannot read', () => {
    const combined = (parameters: string, name: string) =>
      suite(
        't',
        'TEST_P(Saves, Agree) {}\nINSTANTIATE_TEST_SUITE_P(All, Saves,\n' +
          `    testing::Combine(${parameters}),\n    [](const auto& p) {\n      return ${name};\n    });\n`,
      );
    const both = 'testing::ValuesIn(builtin_ids()), testing::Values(1U, 2U)';
    const joined = 'std::get<0>(p.param) + "_seed" + std::to_string(std::get<1>(p.param))';
    expect(testNames(combined(both, joined), params)).toEqual([
      't.All/Saves.Agree/python_seed1',
      't.All/Saves.Agree/python_seed2',
      't.All/Saves.Agree/c_sharp_seed1',
      't.All/Saves.Agree/c_sharp_seed2',
    ]);
    for (const [parameters, name] of [
      [both, 'spell(p.param)'],
      [both, 'std::get<0>(p.param) + std::get<2>(p.param)'],
      ['testing::ValuesIn(read_dir()), testing::Values(1U)', joined],
      ['testing::ValuesIn(builtin_ids()), testing::Values(kFirst, 2U)', joined],
      ['testing::ValuesIn(builtin_ids()), testing::Bool()', joined],
    ] as const)
      expect({ parameters, name, names: testNames(combined(parameters, name), params) }).toEqual({
        parameters,
        name,
        names: null,
      });
  });

  it('reads a name generator that the suite defines as a function', () => {
    const named = (body: string) =>
      suite(
        'engine_named_test',
        `TEST_P(Named, Runs) {}\nstd::string spelled(const testing::TestParamInfo<P>& run) {\n${body}\n}\n` +
          'INSTANTIATE_TEST_SUITE_P(X, Named, testing::Combine(testing::Values("c"), testing::Values(1U)),\n' +
          '    spelled);\n',
      );
    expect(testNames(named('    return std::get<0>(run.param) + "_1";'), params)).toEqual([
      'engine_named_test.X/Named.Runs/c_1',
    ]);
    // More than a return is C++, not read here.
    expect(testNames(named('    if (x) return "a";\n    return "b";'), params)).toBeNull();
  });

  it('reads the names of a list that a function of the suite returns', () => {
    const listed = suite(
      'engine_table_test',
      'const std::vector<Case>& cases() {\n    static const std::vector<Case> kCases{\n' +
        '        {"TypeScript", "a.ts"}};\n    return kCases;\n}\nTEST_P(Table, Runs) {}\n' +
        'INSTANTIATE_TEST_SUITE_P(X, Table, testing::ValuesIn(cases()), name);\n',
    );
    expect(testNames(listed, params)).toContain('engine_table_test.X/Table.Runs/TypeScript');
    expect(pick('private_dir', [...all, listed])).toEqual(targets(DIR));
  });

  it('always builds a suite whose names only the binary knows', () => {
    const opaque = suite(
      'engine_odd_test',
      'TEST_P(Odd, Runs) {}\nINSTANTIATE_TEST_SUITE_P(X, Odd, ::testing::ValuesIn(read_dir()));\n',
    );
    const elsewhere = suite('engine_else_test', 'TEST_P(Else, Runs) {}\n');
    expect(pick('private_dir', [...all, opaque, elsewhere])).toEqual(
      targets(DIR, opaque, elsewhere),
    );
  });

  it('builds everything for a test that is not gtest, or a regex it cannot evaluate', () => {
    expect(pick('smoke')).toMatchObject({ kind: 'all' });
    for (const regex of ['(?=x)', '[[:alpha:]]', 'a{2}', '\\d', '(', '*'])
      expect({ regex, ...pick(regex) }).toMatchObject({ regex, kind: 'all' });
  });

  it('says so when nothing matches, rather than building the tree for a typo', () => {
    expect(pick('privte_dir')).toEqual({ kind: 'none', regex: 'privte_dir' });
  });
});

it('reads the names of every parameterised suite in this repository', async () => {
  // Null means "always built": correct, but it would quietly undo the narrowing.
  const opaque: string[] = [];
  const params = languageParams();
  for (const file of new Glob('tests/**/*_test.cpp').scanSync({ cwd: REPO_ROOT })) {
    const text = await Bun.file(`${REPO_ROOT}/${file}`).text();
    if (testNames(suite('t', text), params) === null) opaque.push(file);
  }
  expect(opaque).toEqual([]);
});
