import { assertEquals, assertThrows } from '@std/assert';
import { buildPlan, type Stage } from './pipeline.ts';

const stages: Stage[] = [
  { name: 'prepare', dependencies: [], run: () => Promise.resolve('') },
  { name: 'dmi', dependencies: ['prepare'], run: () => Promise.resolve('') },
  { name: 'logos', dependencies: ['dmi'], run: () => Promise.resolve('') },
  { name: 'nvar-defaults', dependencies: ['logos'], run: () => Promise.resolve('') },
  { name: 'setup-data', dependencies: ['nvar-defaults'], run: () => Promise.resolve('') },
  { name: 'sct', dependencies: ['setup-data'], run: () => Promise.resolve('') },
  { name: 'nvram-erase', dependencies: ['sct'], run: () => Promise.resolve('') },
  { name: 'mcodes', dependencies: ['nvram-erase'], run: () => Promise.resolve('') },
  { name: 'bridge', dependencies: ['mcodes'], run: () => Promise.resolve('') },
  { name: 'export-bin', dependencies: ['bridge'], run: () => Promise.resolve('') },
  { name: 'export-iso', dependencies: ['export-bin'], run: () => Promise.resolve('') },
];

Deno.test('includes dependencies before requested stage', () => {
  assertEquals(buildPlan(stages, ['export-iso']).map((stage) => stage.name), [
    'prepare',
    'dmi',
    'logos',
    'nvar-defaults',
    'setup-data',
    'sct',
    'nvram-erase',
    'mcodes',
    'bridge',
    'export-bin',
    'export-iso',
  ]);
});

Deno.test('rejects an unknown stage', () => {
  assertThrows(() => buildPlan(stages, ['missing']), Error, 'Unknown stage: missing');
});

Deno.test('rejects duplicate stage names', () => {
  assertThrows(() => buildPlan([...stages, stages[0]], ['prepare']), Error, 'Duplicate stage');
});

Deno.test('reports dependency cycles', () => {
  const cyclic: Stage[] = [
    { name: 'one', dependencies: ['two'], run: () => Promise.resolve('') },
    { name: 'two', dependencies: ['one'], run: () => Promise.resolve('') },
  ];
  assertThrows(
    () => buildPlan(cyclic, ['one']),
    Error,
    'Stage dependency cycle: one -> two -> one',
  );
});
