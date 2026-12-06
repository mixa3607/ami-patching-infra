import { join, resolve } from '@std/path';
import { requireFile, run, type Stage } from '@imb760/lib';
import type { MegaracBuildContext } from '../types.ts';

export class ConfigJffs2Stage implements Stage<MegaracBuildContext, void> {
  readonly name = 'config-jffs2';
  readonly dependencies = ['split'] as const;

  async run(context: MegaracBuildContext): Promise<void> {
    const cfg = context.profile.configJffs2;
    const workDir = join(context.workDir, 'config-jffs2');
    await Deno.remove(workDir, { recursive: true }).catch((e) => {
      if (!(e instanceof Deno.errors.NotFound)) throw e;
    });
    await Deno.mkdir(workDir, { recursive: true });

    const defaultShText = `[defaultshell]\ndefault_shell="${cfg.defaultShell}"\n`;
    const usersText = `${cfg.nativeKvmUsers}\n`;

    const extraFiles: { source: string; target: string; mode: number }[] = [];
    for (const extra of cfg.extraFiles) {
      const src = resolve(context.firmwareDir, extra.source);
      await requireFile(src, `config extra file ${extra.target}`);
      const stat = await Deno.stat(src);
      extraFiles.push({ source: src, target: extra.target, mode: (stat.mode ?? 0o644) & 0o777 });
    }

    const outputs = new Map<string, string>();
    const eraseHex = `0x${cfg.eraseBlockSize.toString(16)}`;
    const padHex = `0x${cfg.paddedSize.toString(16)}`;

    for (const partition of cfg.partitions) {
      const input = join(context.workDir, 'partitions/baseline', partition);
      const unpackDir = join(workDir, `unpacked-${partition}`);
      const outPath = join(workDir, partition);

      await run('jefferson', ['--dest', unpackDir, input]);
      await run('chmod', ['-R', 'u+rX', unpackDir]);

      await Deno.writeTextFile(join(unpackDir, 'default_sh'), defaultShText);
      const usersPath = join(unpackDir, 'native-kvm.users');
      await Deno.writeTextFile(usersPath, usersText);
      await Deno.chmod(usersPath, 0o600);

      // Keep the AST2500 virtual USB hub enabled when cdserverapp/hdserverapp
      // drops its last media session; otherwise power-save mode disconnects the
      // shared vHub (taking down native-kvm HID keyboard/mouse too).
      const vmediaConfPath = join(unpackDir, 'vmedia.conf');
      const vmediaConf = await Deno.readTextFile(vmediaConfPath);
      const patchedVmediaConf = vmediaConf.replace(/^power_consumption_enable=1$/m, 'power_consumption_enable=0');
      if (!/^power_consumption_enable=0$/m.test(patchedVmediaConf)) {
        throw new Error(`vmedia.conf missing power_consumption_enable entry in ${partition}`);
      }
      if (patchedVmediaConf !== vmediaConf) {
        await Deno.writeTextFile(vmediaConfPath, patchedVmediaConf);
      }

      for (const extra of extraFiles) {
        const dest = join(unpackDir, extra.target);
        await Deno.copyFile(extra.source, dest);
        await Deno.chmod(dest, extra.mode);
      }

      await run('fakeroot', [
        'mkfs.jffs2',
        '--little-endian',
        `--eraseblock=${eraseHex}`,
        `--pad=${padHex}`,
        `--root=${unpackDir}`,
        `--output=${outPath}`,
      ]);

      const size = (await Deno.stat(outPath)).size;
      if (size !== cfg.paddedSize) {
        throw new Error(`Unexpected JFFS2 size for ${partition}: expected ${cfg.paddedSize}, got ${size}`);
      }
      await run('jffs2dump', ['-c', outPath]);
      outputs.set(partition, outPath);
    }

    context.outputs.configPartitions = outputs;
  }
}
