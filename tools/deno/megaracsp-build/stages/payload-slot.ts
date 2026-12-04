import { join, relative, resolve } from '@std/path';
import { requireFile, run, runCapture, sha256Bytes, sha256File, type Stage } from '@imb760/lib';
import type { MegaracBuildContext } from '../types.ts';

const RESERVED_NAMES = new Set([
  'payloads.list',
  'verify-manifest.sh',
  'provenance',
  'manifest.sha256',
  'manifest.sum',
]);

async function collectFilesSorted(root: string): Promise<string[]> {
  const results: string[] = [];
  async function walk(dir: string): Promise<void> {
    for await (const entry of Deno.readDir(dir)) {
      const full = join(dir, entry.name);
      if (entry.isDirectory) {
        await walk(full);
      } else if (entry.isFile) {
        results.push(`./${relative(root, full)}`);
      }
    }
  }
  await walk(root);
  results.sort();
  return results;
}

export class PayloadSlotStage implements Stage<MegaracBuildContext, void> {
  readonly name = 'payload-slot';
  readonly dependencies = ['split'] as const;

  async run(context: MegaracBuildContext): Promise<void> {
    const slotCfg = context.profile.payloadSlot;
    const workDir = join(context.workDir, 'payload-slot');
    const stageDir = join(workDir, 'root');
    await Deno.remove(workDir, { recursive: true }).catch((e) => {
      if (!(e instanceof Deno.errors.NotFound)) throw e;
    });
    await Deno.mkdir(stageDir, { recursive: true });

    const verifyScript = resolve(context.firmwareDir, slotCfg.verifyManifestScript);
    await requireFile(verifyScript, 'verify-manifest.sh');
    await Deno.copyFile(verifyScript, join(stageDir, 'verify-manifest.sh'));
    await Deno.chmod(join(stageDir, 'verify-manifest.sh'), 0o755);

    const payloadNames: string[] = [];
    for await (const entry of Deno.readDir(context.payloadsDir)) {
      if (!entry.isDirectory) continue;
      if (!/^[A-Za-z0-9_.-]+$/.test(entry.name) || RESERVED_NAMES.has(entry.name)) {
        throw new Error(`Invalid or reserved payload directory name: ${entry.name}`);
      }
      payloadNames.push(entry.name);
    }
    payloadNames.sort();
    if (payloadNames.length === 0) {
      throw new Error(`No payload directories found in ${context.payloadsDir}`);
    }

    for (const name of payloadNames) {
      const src = join(context.payloadsDir, name);
      const dst = join(stageDir, name);
      await run('cp', ['-a', src, dst]);
      await run('chmod', ['-R', 'u+rX', dst]);
    }

    await Deno.writeTextFile(join(stageDir, 'payloads.list'), `${payloadNames.join('\n')}\n`);

    let commit = 'unknown';
    let branch = 'unknown';
    let epoch = Deno.env.get('SOURCE_DATE_EPOCH') ?? '';
    try {
      commit = (await runCapture('git', ['rev-parse', 'HEAD'], { cwd: context.repoRoot })).trim();
      branch = (await runCapture('git', ['symbolic-ref', '--short', '-q', 'HEAD'], { cwd: context.repoRoot }))
        .trim() || 'detached';
      if (!epoch) {
        epoch = (await runCapture('git', ['show', '-s', '--format=%ct', 'HEAD'], { cwd: context.repoRoot })).trim();
      }
    } catch {
      // Git metadata is absent inside Docker build contexts.
    }
    if (!epoch) epoch = '0';

    const provenanceLines = [
      'format=1',
      `commit=${commit}`,
      `branch=${branch}`,
      `source_date_epoch=${epoch}`,
    ];
    for (const name of payloadNames) {
      const payloadRoot = join(stageDir, name);
      const files = await collectFilesSorted(payloadRoot);
      const lines: string[] = [];
      for (const rel of files) {
        const digest = await sha256File(join(payloadRoot, rel));
        lines.push(`${digest}  ${rel}\n`);
      }
      const payloadDigest = await sha256Bytes(new TextEncoder().encode(lines.join('')));
      provenanceLines.push(`payload_${name}=${payloadDigest}`);
    }
    await Deno.writeTextFile(join(stageDir, 'provenance'), `${provenanceLines.join('\n')}\n`);

    const allFiles = (await collectFilesSorted(stageDir)).filter(
      (p) => p !== './manifest.sha256' && p !== './manifest.sum',
    );
    const shaLines: string[] = [];
    const sumLines: string[] = [];
    for (const rel of allFiles) {
      shaLines.push(`${await sha256File(join(stageDir, rel))}  ${rel}`);
      const sumOut = (await runCapture('sum', [rel], { cwd: stageDir })).trimEnd();
      sumLines.push(sumOut);
    }
    await Deno.writeTextFile(join(stageDir, 'manifest.sha256'), `${shaLines.join('\n')}\n`);
    await Deno.writeTextFile(join(stageDir, 'manifest.sum'), `${sumLines.join('\n')}\n`);

    const outPath = join(workDir, slotCfg.partition);
    await run('mkfs.cramfs', ['-N', 'little', '-n', slotCfg.volumeName, stageDir, outPath]);
    await run('fsck.cramfs', [outPath]);

    const size = (await Deno.stat(outPath)).size;
    if (size > slotCfg.maxSize) {
      throw new Error(`Payload slot CramFS is ${size} bytes, exceeding ${slotCfg.maxSize}`);
    }
    context.outputs.payloadSlot = outPath;
  }
}
