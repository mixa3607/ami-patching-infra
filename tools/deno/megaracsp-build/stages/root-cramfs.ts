import { join, resolve } from '@std/path';
import { requireFile, run, type Stage } from '@imb760/lib';
import type { MegaracBuildContext } from '../types.ts';

const PAYLOAD_MOUNT_INIT = `#!/bin/sh
### BEGIN INIT INFO
# Provides:          payload-mount
# Required-Start:    mountall
# Required-Stop:
# Default-Start:     S
# Default-Stop:
# Short-Description: Mount generic CramFS payload slot early
### END INIT INFO

case "$1" in
\tstart)
\t\t/usr/local/sbin/payload-bootstrap mount
\t\t;;
esac
`;

// Single fakeroot session preserves device nodes and root ownership from the
// stock CramFS while injecting payload-loop, payload-bootstrap, and init hooks.
const FAKEROOT_REPACK_SCRIPT = `
set -eu
src_root=$1
loop_bin=$2
bootstrap_sh=$3
mount_init=$4
unpack_dir=$5
out_cramfs=$6
drop_zoneinfo=$7
volume_name=$8

fsck.cramfs --extract="$unpack_dir" "$src_root"
mkdir -p "$unpack_dir/usr/local/sbin" "$unpack_dir/etc/init.d" "$unpack_dir/etc/rcS.d" "$unpack_dir/etc/rc3.d"
cp "$loop_bin" "$unpack_dir/usr/local/sbin/payload-loop"
cp "$bootstrap_sh" "$unpack_dir/usr/local/sbin/payload-bootstrap"
cp "$mount_init" "$unpack_dir/etc/init.d/payload-mount.sh"
chmod 755 "$unpack_dir/etc/init.d/payload-mount.sh" \
  "$unpack_dir/usr/local/sbin/payload-loop" \
  "$unpack_dir/usr/local/sbin/payload-bootstrap"
chown 0:0 "$unpack_dir/usr/local/sbin/payload-loop" \
  "$unpack_dir/usr/local/sbin/payload-bootstrap"
ln -s ../init.d/payload-mount.sh "$unpack_dir/etc/rcS.d/S19payload-mount.sh"

{
  while IFS= read -r line; do
    if [ "$line" = "exit 0" ]; then
      printf '\\n[ "$ACTION" = start ] && ( sleep 5; /usr/local/sbin/payload-bootstrap adviserd ) &\\n'
    fi
    printf '%s\\n' "$line"
  done < "$unpack_dir/etc/init.d/adviserd.sh"
} > "$unpack_dir/etc/init.d/adviserd.sh.new"
mv "$unpack_dir/etc/init.d/adviserd.sh.new" "$unpack_dir/etc/init.d/adviserd.sh"
chmod 755 "$unpack_dir/etc/init.d/adviserd.sh"

if [ "$drop_zoneinfo" = legacy ]; then
  rm -rf "$unpack_dir/usr/share/zoneinfo/SystemV" "$unpack_dir/usr/share/zoneinfo/posixrules"
elif [ "$drop_zoneinfo" = posix ]; then
  rm -rf "$unpack_dir/usr/share/zoneinfo/posix"
fi

mkfs.cramfs -N little -b 4096 -e 0 -n "$volume_name" "$unpack_dir" "$out_cramfs"
`;

export class RootCramfsStage implements Stage<MegaracBuildContext, void> {
  readonly name = 'root-cramfs';
  readonly dependencies = ['split'] as const;

  async run(context: MegaracBuildContext): Promise<void> {
    const cfg = context.profile.rootFs;
    const srcRoot = join(context.workDir, 'partitions/baseline', cfg.partition);
    const bootstrapScript = resolve(context.firmwareDir, cfg.bootstrapScript);

    await requireFile(srcRoot, 'baseline root CramFS');
    await requireFile(context.payloadLoopBinary, 'payload-loop binary');
    await requireFile(bootstrapScript, 'payload-bootstrap.sh');

    const srcSize = (await Deno.stat(srcRoot)).size;
    if (srcSize !== cfg.expectedSourceSize) {
      throw new Error(`Unexpected baseline root CramFS size: expected ${cfg.expectedSourceSize}, got ${srcSize}`);
    }

    const workDir = join(context.workDir, 'root-cramfs');
    await Deno.remove(workDir, { recursive: true }).catch((e) => {
      if (!(e instanceof Deno.errors.NotFound)) throw e;
    });
    await Deno.mkdir(workDir, { recursive: true });

    const mountInitFile = join(workDir, 'payload-mount.sh');
    await Deno.writeTextFile(mountInitFile, PAYLOAD_MOUNT_INIT);

    const unpackDir = join(workDir, 'root');
    const outPath = join(workDir, cfg.partition);
    await run('fakeroot', [
      'sh',
      '-c',
      FAKEROOT_REPACK_SCRIPT,
      'sh',
      srcRoot,
      context.payloadLoopBinary,
      bootstrapScript,
      mountInitFile,
      unpackDir,
      outPath,
      cfg.dropZoneinfo,
      cfg.volumeName,
    ]);

    const outSize = (await Deno.stat(outPath)).size;
    if (outSize > cfg.maxSize) {
      throw new Error(`Rebuilt root CramFS is ${outSize} bytes, exceeding ${cfg.maxSize}`);
    }
    await run('fsck.cramfs', ['-v', outPath]);
    context.outputs.rootFs = outPath;
  }
}
