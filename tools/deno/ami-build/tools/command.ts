export async function requireFile(path: string, description: string): Promise<void> {
  try {
    if (!(await Deno.stat(path)).isFile) throw new Error();
  } catch {
    throw new Error(`${description} not found: ${path}`);
  }
}

export async function run(command: string, args: string[]): Promise<void> {
  console.log(`+ ${[command, ...args].map(formatArgument).join(' ')}`);

  let status: Deno.CommandStatus;
  try {
    status = await new Deno.Command(command, { args }).spawn().status;
  } catch (error) {
    if (error instanceof Deno.errors.NotFound) throw new Error(`Command not found: ${command}`);
    throw error;
  }
  if (!status.success) throw new Error(`${command} exited with code ${status.code}`);
}

function formatArgument(value: string): string {
  return /^[a-zA-Z0-9_./:=+,-]+$/.test(value) ? value : JSON.stringify(value);
}
