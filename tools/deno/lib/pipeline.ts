export interface Stage<TContext, TResult = string> {
  readonly name: string;
  readonly dependencies: readonly string[];
  run(context: TContext): Promise<TResult>;
}

export function buildPlan<TContext, TResult = string>(
  stages: readonly Stage<TContext, TResult>[],
  requested: readonly string[],
): Stage<TContext, TResult>[] {
  const byName = new Map<string, Stage<TContext, TResult>>();
  for (const stage of stages) {
    if (byName.has(stage.name)) throw new Error(`Duplicate stage: ${stage.name}`);
    byName.set(stage.name, stage);
  }

  const selected = new Set<string>();
  const visiting: string[] = [];
  const plan: Stage<TContext, TResult>[] = [];

  function include(name: string): void {
    const stage = byName.get(name);
    if (!stage) throw new Error(`Unknown stage: ${name}`);
    if (selected.has(name)) return;

    const cycleStart = visiting.indexOf(name);
    if (cycleStart !== -1) {
      throw new Error(
        `Stage dependency cycle: ${[...visiting.slice(cycleStart), name].join(' -> ')}`,
      );
    }

    visiting.push(name);
    for (const dependency of stage.dependencies) include(dependency);
    visiting.pop();
    selected.add(name);
    plan.push(stage);
  }

  for (const name of requested) include(name);
  return plan;
}
