import { basename, dirname, extname, isAbsolute, join, relative, SEPARATOR as sep } from '@std/path';
import { requireFile, run } from '@imb760/lib';
import type { BuildContext } from '../types.ts';
import { ArtifactPublisher } from './artifacts.ts';

const reproducibleIsoDate = '1970010100000000';

export class IsoExporter {
  constructor(private readonly context: BuildContext) {}

  outputPath(): string {
    const name = this.context.profile.exportIso.isoName.replaceAll(
      '{version}',
      this.context.version,
    );
    if (basename(name) !== name || extname(name).toLowerCase() !== '.iso') {
      throw new Error('Rendered ISO name must be an ISO filename');
    }
    return join(this.context.buildDir, name);
  }

  async export(finalRom: string): Promise<string> {
    const output = this.outputPath();
    const staging = join(this.context.buildDir, 'work/export-iso');
    const files = this.context.profile.exportIso.addFiles.map((entry) => ({
      path: entry.target,
      source: join(this.context.repoRoot, entry.source),
      destination: join(staging, entry.target),
    }));
    const stagedRom = join(staging, basename(finalRom));
    validateDestinations(staging, [stagedRom, ...files.map((file) => file.destination)]);

    const repoRoot = await Deno.realPath(this.context.repoRoot);
    for (const file of files) {
      await requireFile(file.source, `ISO file '${file.path}'`);
      file.source = await Deno.realPath(file.source);
      const repoRelative = relative(repoRoot, file.source);
      if (
        isAbsolute(repoRelative) || repoRelative === '..' || repoRelative.startsWith(`..${sep}`)
      ) {
        throw new Error(`ISO file must stay within the repository root: ${file.path}`);
      }
    }

    await requireFile(finalRom, 'final BIN');
    await Deno.remove(staging, { recursive: true }).catch((error: unknown) => {
      if (!(error instanceof Deno.errors.NotFound)) throw error;
    });
    await Deno.mkdir(staging, { recursive: true });
    await copyForIso(finalRom, stagedRom);
    for (const file of files) await copyForIso(file.source, file.destination);
    await normalizeTimestamps(staging);

    await run('xorriso', [
      '--no_rc',
      '-as',
      'mkisofs',
      '-iso-level',
      '3',
      '-uid',
      '0',
      '-gid',
      '0',
      '-dir-mode',
      '0755',
      '-file-mode',
      '0644',
      `--modification-date=${reproducibleIsoDate}`,
      '--set_all_file_dates',
      'set_to_mtime',
      '-o',
      output,
      staging,
    ]);

    const actualSize = (await Deno.stat(output)).size;
    if (actualSize > this.context.profile.exportIso.isoSize) {
      throw new Error(
        `ISO is ${actualSize} bytes, larger than configured size ${this.context.profile.exportIso.isoSize}`,
      );
    }
    await Deno.truncate(output, this.context.profile.exportIso.isoSize);
    await new ArtifactPublisher(this.context).record('export-iso', output);
    return output;
  }
}

async function copyForIso(source: string, destination: string): Promise<void> {
  await Deno.mkdir(dirname(destination), { recursive: true });
  await Deno.copyFile(source, destination);
  await Deno.chmod(destination, 0o644);
}

async function normalizeTimestamps(path: string): Promise<void> {
  for await (const entry of Deno.readDir(path)) {
    const child = join(path, entry.name);
    if (entry.isDirectory) await normalizeTimestamps(child);
    else await Deno.utime(child, 0, 0);
  }
  await Deno.utime(path, 0, 0);
}

function validateDestinations(staging: string, destinations: readonly string[]): void {
  const paths = destinations.map((destination) => relative(staging, destination));
  for (let index = 0; index < paths.length; index++) {
    for (const previous of paths.slice(0, index)) {
      if (
        paths[index] === previous || paths[index].startsWith(`${previous}${sep}`) ||
        previous.startsWith(`${paths[index]}${sep}`)
      ) {
        throw new Error(`Conflicting ISO destinations: ${previous} and ${paths[index]}`);
      }
    }
  }
}
