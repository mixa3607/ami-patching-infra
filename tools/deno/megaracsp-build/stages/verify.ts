import { join, resolve } from '@std/path';
import { bytesEqual, run, runUefiModTools, sha256File, type Stage } from '@imb760/lib';
import { z } from 'zod';
import type { MegaracBuildContext } from '../types.ts';

const ubootEnvSchema = z.object({
  variables: z.record(z.string(), z.string()),
}).passthrough();

export class VerifyStage implements Stage<MegaracBuildContext, void> {
  readonly name = 'verify';
  readonly dependencies = ['combine'] as const;

  async run(context: MegaracBuildContext): Promise<void> {
    const finalImage = context.outputs.finalImage;
    if (!finalImage) throw new Error('verify requires combine output');

    const stat = await Deno.stat(finalImage);
    if (stat.size !== context.profile.baseline.size) {
      throw new Error(`Final BMC image size mismatch: expected ${context.profile.baseline.size}, got ${stat.size}`);
    }

    const verifyDir = join(context.workDir, 'verified');
    const partsDir = join(verifyDir, 'partitions');
    const baselineDir = join(context.workDir, 'partitions/baseline');
    await Deno.remove(verifyDir, { recursive: true }).catch((e) => {
      if (!(e instanceof Deno.errors.NotFound)) throw e;
    });
    await Deno.mkdir(partsDir, { recursive: true });

    await runUefiModTools(context.repoRoot, [
      'bin',
      'split',
      '--input',
      finalImage,
      '--table',
      context.partitionsTablePath,
      '--output',
      partsDir,
    ]);

    // 1. Verify U-Boot MAC variables in final image.
    const envJson = join(verifyDir, 'uboot-env.json');
    await runUefiModTools(context.repoRoot, [
      'uboot',
      'env-read',
      '--input',
      join(partsDir, context.profile.ubootEnv.partition),
      '--output',
      envJson,
    ]);
    const env = ubootEnvSchema.parse(JSON.parse(await Deno.readTextFile(envJson)));
    for (const key of context.profile.ubootEnv.macVariables) {
      if (env.variables[key] !== context.mac) {
        throw new Error(`Final U-Boot env ${key} mismatch: got ${env.variables[key]}`);
      }
    }

    // 2. Verify firmware-info record byte-for-byte.
    const [expectedInfo, actualInfo] = await Promise.all([
      Deno.readFile(context.outputs.firmwareInfo!),
      Deno.readFile(join(partsDir, context.profile.firmwareInfo.partition)),
    ]);
    if (!bytesEqual(expectedInfo, actualInfo)) {
      throw new Error('Final firmware-info partition mismatch');
    }

    // 3. Verify all 3 JFFS2 config partitions unpack and contain expected files.
    const expectedDefaultSh = `[defaultshell]\ndefault_shell="${context.profile.configJffs2.defaultShell}"\n`;
    const expectedUsers = `${context.profile.configJffs2.nativeKvmUsers}\n`;
    for (const partition of context.profile.configJffs2.partitions) {
      const dest = join(verifyDir, `jffs2-${partition}`);
      await run('jefferson', ['--dest', dest, join(partsDir, partition)]);
      const actualDefaultSh = await Deno.readTextFile(join(dest, 'default_sh'));
      if (actualDefaultSh !== expectedDefaultSh) {
        throw new Error(`default_sh mismatch in ${partition}`);
      }
      const actualUsers = await Deno.readTextFile(join(dest, 'native-kvm.users'));
      if (actualUsers !== expectedUsers) {
        throw new Error(`native-kvm.users mismatch in ${partition}`);
      }
      for (const extra of context.profile.configJffs2.extraFiles) {
        const [expectedExtra, actualExtra] = await Promise.all([
          Deno.readFile(resolve(context.firmwareDir, extra.source)),
          Deno.readFile(join(dest, extra.target)),
        ]);
        if (!bytesEqual(expectedExtra, actualExtra)) {
          throw new Error(`${extra.target} mismatch in ${partition}`);
        }
      }
    }

    // 4. Verify root CramFS byte-for-byte.
    const [expectedRoot, actualRoot] = await Promise.all([
      Deno.readFile(context.outputs.rootFs!),
      Deno.readFile(join(partsDir, context.profile.rootFs.partition)),
    ]);
    if (!bytesEqual(expectedRoot, actualRoot)) {
      throw new Error('Final root CramFS partition mismatch');
    }

    // 5. Verify payload slot prefix matches CramFS and tail is erased NOR (0xFF).
    const [expectedSlot, actualSlot] = await Promise.all([
      Deno.readFile(context.outputs.payloadSlot!),
      Deno.readFile(join(partsDir, context.profile.payloadSlot.partition)),
    ]);
    if (actualSlot.length !== context.profile.payloadSlot.maxSize) {
      throw new Error(`Unexpected payload slot partition size: ${actualSlot.length}`);
    }
    if (!bytesEqual(expectedSlot, actualSlot.subarray(0, expectedSlot.length))) {
      throw new Error('Final payload slot CramFS prefix mismatch');
    }
    for (let i = expectedSlot.length; i < actualSlot.length; i++) {
      if (actualSlot[i] !== 0xff) {
        throw new Error(`Payload slot tail is not erased NOR (0xFF) at offset 0x${i.toString(16)}`);
      }
    }

    // 6. Verify untouched partitions are byte-for-byte identical to baseline.
    for (const partition of context.profile.untouchedPartitions) {
      const [baseBytes, finalBytes] = await Promise.all([
        Deno.readFile(join(baselineDir, partition)),
        Deno.readFile(join(partsDir, partition)),
      ]);
      if (!bytesEqual(baseBytes, finalBytes)) {
        throw new Error(`Unexpected modification in untouched partition: ${partition}`);
      }
    }

    // 7. Write build manifest.json with final + partition SHA-256 digests.
    const partitionDigests: Record<string, string> = {};
    const names: string[] = [];
    for await (const entry of Deno.readDir(partsDir)) {
      if (entry.isFile) names.push(entry.name);
    }
    names.sort();
    for (const name of names) {
      partitionDigests[name] = await sha256File(join(partsDir, name));
    }

    const finalSha = await sha256File(finalImage);
    const manifest = {
      version: context.version,
      release: context.releaseDigits,
      mac: context.mac,
      baseline: context.profile.baseline.sha256,
      final_image: finalImage,
      final_sha256: finalSha,
      partitions: partitionDigests,
    };
    await Deno.writeTextFile(
      join(context.buildDir, 'manifest.json'),
      `${JSON.stringify(manifest, null, 2)}\n`,
    );
    console.log(`Verified BMC image (${finalSha}) and wrote manifest.json`);
  }
}
