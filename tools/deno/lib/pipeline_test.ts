import { assertEquals, assertThrows } from '@std/assert';
import { buildPlan, type Stage } from './pipeline.ts';

const stages: Stage<unknown>[] = [
  { name: 'prepare', dependencies: [], run: () => Promise.resolve('') },
  { name: 'patch', dependencies: ['prepare'], run: () => Promise.resolve('') },
  { name: 'verify', dependencies: ['patch'], run: () => Promise.resolve('') },
  { name: 'export', dependencies: ['verify'], run: () => Promise.resolve('') },
];

Deno.test('includes dependencies before requested stage', () => {
  assertEquals(buildPlan(stages, ['export']).map((stage) => stage.name), [
    'prepare',
    'patch',
    'verify',
    'export',
  ]);
});

Deno.test('rejects an unknown stage', () => {
  assertThrows(() => buildPlan(stages, ['missing']), Error, 'Unknown stage: missing');
});

Deno.test('rejects duplicate stage names', () => {
  assertThrows(() => buildPlan([...stages, stages[0]], ['prepare']), Error, 'Duplicate stage');
});

Deno.test('reports dependency cycles', () => {
  const cyclic: Stage<unknown>[] = [
    { name: 'one', dependencies: ['two'], run: () => Promise.resolve('') },
    { name: 'two', dependencies: ['one'], run: () => Promise.resolve('') },
  ];
  assertThrows(
    () => buildPlan(cyclic, ['one']),
    Error,
    'Stage dependency cycle: one -> two -> one',
  );
});
