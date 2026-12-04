import { join } from 'node:path';
import { requireFile, run } from './command.ts';

export class BridgeBuilder {
  async build(component: string, buildDir: string, efiName: string): Promise<string> {
    await requireFile(join(component, 'Makefile'), 'bridge Makefile');
    const output = join(buildDir, efiName);
    await run('make', ['-C', component, `BUILD_DIR=${buildDir}`, 'clean', 'all']);
    await requireFile(output, 'built bridge EFI');
    return output;
  }
}
