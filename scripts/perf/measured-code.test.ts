import { describe, expect, it } from 'bun:test';
import { mkdirSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';

import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import { qualifiedName, unlistedCode } from './measured-code.ts';
import { GLOBAL_SOURCES, KERNEL_SOURCES } from './micro.ts';

describe('what a micro kernel ran', () => {
  it('reads the qualified name out of what callgrind prints', () => {
    const names = {
      'ulsp::core::hash64(std::basic_string_view<char, std::char_traits<char> >)':
        'ulsp::core::hash64',
      'ulsp::analysis::types::RuleIndex::rows_named(std::string) const':
        'ulsp::analysis::types::RuleIndex::rows_named',
      'ulsp::plugin::(anonymous namespace)::load(ulsp::plugin::OfficialPlugin const&)':
        'ulsp::plugin::anonymous::load',
      'void ulsp::core::Once::call<ulsp::analysis::parse::Queries::routes() const::{lambda()#1}>(x)':
        'ulsp::core::Once::call',
      "ulsp::plugin::(anonymous namespace)::TreeReader::read(int) [clone .constprop.0]'2":
        'ulsp::plugin::anonymous::TreeReader::read',
      'std::pair<int, std::vector<ulsp::analysis::types::NodeRule> > std::copy<int>(int)':
        'std::copy',
    };
    for (const [printed, name] of Object.entries(names)) expect(qualifiedName(printed)).toBe(name);
  });

  it('names each file that defines what ran and that the kernel does not list', () => {
    using root = scratchDir('ulsp-measured-code-');
    const files = {
      'analysis/src/extract/rules.cpp': 'Rules rules_of(int a) { return kind_named(a); }',
      'analysis/src/extract/words.cpp': 'Kind kind_named(int a) { return {}; }',
      'analysis/src/types/index.cpp': 'Index::Index(int a) {}',
      'analysis/src/types/other.cpp': 'void f() { Index(1); }',
      'engine/src/core/hash.cpp': 'int hash(int a) { return a; }',
      'engine/src/core/value.hpp': 'int inlined(int a) { return a; }',
    };
    for (const [file, text] of Object.entries(files)) {
      mkdirSync(dirname(join(root.dir, file)), { recursive: true });
      writeFileSync(join(root.dir, file), text);
    }
    const profile = [
      'fn=(1) ulsp::analysis::extract::rules_of(int)',
      'cfn=(2) ulsp::analysis::extract::kind_named(int)',
      'cfn=(3) ulsp::analysis::types::Index::Index(int)',
      'cfn=(4) ulsp::core::hash(int)',
      'cfn=(5) ulsp::core::inlined(int)',
      'cfn=(6) ulsp::perf::anonymous::run()',
      'cfn=(7) ts_query_new',
      'cfn=(2)',
    ].join('\n');
    const words = 'analysis/src/extract/rules.cpp or analysis/src/extract/words.cpp';
    expect(unlistedCode(profile, [], root.dir)).toEqual([
      'ulsp::analysis::extract::rules_of (analysis/src/extract/rules.cpp)',
      `ulsp::analysis::extract::kind_named (${words})`,
      'ulsp::analysis::types::Index::Index (analysis/src/types/index.cpp)',
      'ulsp::core::hash (engine/src/core/hash.cpp)',
    ]);
    const some = ['analysis/src/extract/', 'engine/src/core/hash.cpp'];
    expect(unlistedCode(profile, some, root.dir)).toEqual([
      'ulsp::analysis::types::Index::Index (analysis/src/types/index.cpp)',
    ]);
  });

  // What a run of load_python printed, in part. The first list of it had none of these.
  it('finds a language that loads in the files its kernel lists', () => {
    const profile = [
      'fn=(1) ulsp::analysis::extract::rules_from_plugin(ulsp::plugin::Plugin const&)',
      'cfn=(2) ulsp::analysis::extract::def_kind_named(std::basic_string_view<char>)',
      'cfn=(3) ulsp::analysis::types::from_plugin(ulsp::plugin::TypeRuleTables const&)',
      'cfn=(4) ulsp::analysis::types::RuleIndex::RuleIndex(TypeRules, TSLanguage const*)',
      'cfn=(5) ulsp::core::hash64(std::basic_string_view<char>)',
      'cfn=(6) ulsp::core::thread_cpu_time()',
    ].join('\n');
    expect(unlistedCode(profile, [], REPO_ROOT)).toHaveLength(6);
    const listed = [...(KERNEL_SOURCES.load_python ?? []), ...GLOBAL_SOURCES];
    expect(unlistedCode(profile, listed, REPO_ROOT)).toEqual([]);
  });
});
