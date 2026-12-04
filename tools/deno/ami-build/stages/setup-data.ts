import { join } from '@std/path';
import type { Stage } from '@imb760/lib';
import { resolveProfilePath } from '../profile.ts';
import { IfrExtractor } from '../tools/ifr-extractor.ts';
import { type SetupDataPatch, SetupDataTool } from '../tools/setup-data.ts';
import type { FirmwareExtraction } from '../tools/uefitool-ne.ts';
import { UefiToolNe } from '../tools/uefitool-ne.ts';
import { UefiToolOe } from '../tools/uefitool-oe.ts';
import type { BuildContext } from '../types.ts';

interface PatchJob {
  form: BuildContext['profile']['forms'][number];
  patch: string;
}

export class SetupDataStage implements Stage<BuildContext> {
  readonly name = 'setup-data';
  readonly dependencies = ['nvar-defaults'] as const;

  async run(context: BuildContext): Promise<string> {
    if (!context.currentRom) throw new Error('setup-data requires patched NVAR defaults');

    const output = join(context.buildDir, '40-setup-data.rom');
    const workDir = join(context.buildDir, 'work/setup-data');
    const extractedDir = join(workDir, 'extracted');
    const setupDataFile = join(extractedDir, 'setup-data.bin');
    const reader = new UefiToolNe(context);
    const ifrExtractor = new IfrExtractor(context);
    const setupData = new SetupDataTool(context);
    const editor = new UefiToolOe(context);
    const jobs = await this.#activePatches(context, setupData);

    console.log(`Patching SetupData in ${context.currentRom} -> ${output}`);
    await Deno.copyFile(context.currentRom, output);
    if (jobs.length === 0) return output;

    const formFiles = new Map(jobs.map((job) => [
      job.form.name,
      join(extractedDir, 'forms', `${job.form.name}.sct`),
    ]));
    const extractions: FirmwareExtraction[] = [
      { path: context.profile.setupData.firmwarePath, output: setupDataFile, mode: 'body' },
      ...jobs.map((job) => ({
        path: job.form.firmwarePath,
        output: formFiles.get(job.form.name)!,
        mode: 'section' as const,
      })),
    ];
    await reader.extract(output, extractedDir, extractions);

    const patches: SetupDataPatch[] = [];
    for (const job of jobs) {
      patches.push({
        form: job.form.name,
        ifr: await ifrExtractor.extractJson(formFiles.get(job.form.name)!),
        patch: job.patch,
      });
    }
    const patched = await setupData.applyPatches(
      setupDataFile,
      patches,
      join(workDir, 'patched'),
    );
    await editor.replaceBody(output, context.profile.setupData.firmwarePath, patched);
    return output;
  }

  async #activePatches(context: BuildContext, setupData: SetupDataTool): Promise<PatchJob[]> {
    const jobs: PatchJob[] = [];
    for (const form of context.profile.forms) {
      const patch = resolveProfilePath(
        context.boardDir,
        context.profile.setupData.patchPattern,
        { form: form.name },
      );
      if (await setupData.hasChanges(patch)) jobs.push({ form, patch });
    }
    return jobs;
  }
}
