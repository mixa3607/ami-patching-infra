export async function requireFile(path: string, description: string): Promise<void> {
  try {
    if (!(await Deno.stat(path)).isFile) throw new Error();
  } catch {
    throw new Error(`${description} not found: ${path}`);
  }
}

export async function run(command: string, args: readonly string[], options?: { cwd?: string }): Promise<void> {
  console.log(`+ ${[command, ...args].map(formatArgument).join(' ')}`);

  let status: Deno.CommandStatus;
  try {
    status = await new Deno.Command(command, { args: [...args], cwd: options?.cwd }).spawn().status;
  } catch (error) {
    if (error instanceof Deno.errors.NotFound) throw new Error(`Command not found: ${command}`);
    throw error;
  }
  if (!status.success) throw new Error(`${command} exited with code ${status.code}`);
}

export async function runCapture(
  command: string,
  args: readonly string[],
  options?: { cwd?: string },
): Promise<string> {
  let output: Deno.CommandOutput;
  try {
    output = await new Deno.Command(command, {
      args: [...args],
      cwd: options?.cwd,
      stdout: 'piped',
      stderr: 'piped',
    }).output();
  } catch (error) {
    if (error instanceof Deno.errors.NotFound) throw new Error(`Command not found: ${command}`);
    throw error;
  }
  if (!output.success) {
    const stderr = new TextDecoder().decode(output.stderr).trim();
    throw new Error(`${command} exited with code ${output.code}${stderr ? `: ${stderr}` : ''}`);
  }
  return new TextDecoder().decode(output.stdout);
}

export async function gitVersion(repoRoot: string): Promise<string> {
  const fromEnv = Deno.env.get('REPO_GIT_REF');
  if (fromEnv) return fromEnv;

  try {
    const tags = await runCapture('git', ['tag', '--points-at', 'HEAD'], { cwd: repoRoot });
    const tag = tags.split('\n')[0].replaceAll('+', '').trim();
    if (tag) return tag;
    return (await runCapture('git', ['rev-parse', '--short', 'HEAD'], { cwd: repoRoot })).trim();
  } catch {
    return 'dev';
  }
}

function formatArgument(value: string): string {
  return /^[a-zA-Z0-9_./:=+,-]+$/.test(value) ? value : JSON.stringify(value);
}
