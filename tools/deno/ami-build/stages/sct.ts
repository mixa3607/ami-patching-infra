import { join } from '@std/path';
import type { Stage } from '@imb760/lib';
import { resolveProfilePath } from '../profile.ts';
import { IfrExtractor } from '../tools/ifr-extractor.ts';
import { SctTool } from '../tools/sct.ts';
import type { FirmwareExtraction } from '../tools/uefitool-ne.ts';
import { UefiToolNe } from '../tools/uefitool-ne.ts';
import { type FirmwareReplacement, UefiToolOe } from '../tools/uefitool-oe.ts';
import type { BuildContext } from '../types.ts';

interface PatchJob {
  form: BuildContext['profile']['forms'][number];
  patch: string;
}

export class SctStage implements Stage<BuildContext> {
  readonly name = 'sct';
  readonly dependencies = ['setup-data'] as const;

  async run(context: BuildContext): Promise<string> {
    if (!context.currentRom) throw new Error('sct requires a SetupData-patched ROM');

    const output = join(context.buildDir, '50-sct.rom');
    const workDir = join(context.buildDir, 'work/sct');
    const extractedDir = join(workDir, 'extracted');
    const reader = new UefiToolNe(context);
    const ifrExtractor = new IfrExtractor(context);
    const sct = new SctTool(context);
    const editor = new UefiToolOe(context);
    const jobs = await this.#activePatches(context, sct);

    console.log(`Patching SCT in ${context.currentRom} -> ${output}`);
    await Deno.copyFile(context.currentRom, output);
    if (jobs.length === 0) return output;

    const formFiles = new Map(jobs.map((job) => [
      job.form.name,
      join(extractedDir, 'forms', `${job.form.name}.sct`),
    ]));
    const extractions: FirmwareExtraction[] = jobs.map((job) => ({
      path: job.form.firmwarePath,
      output: formFiles.get(job.form.name)!,
      mode: 'section',
    }));
    await reader.extract(output, extractedDir, extractions);

    const replacements: FirmwareReplacement[] = [];
    for (const job of jobs) {
      const source = formFiles.get(job.form.name)!;
      const patched = join(workDir, 'patched', `${job.form.name}.sct`);
      await sct.applyPatch(
        source,
        await ifrExtractor.extractJson(source),
        job.patch,
        patched,
      );
      replacements.push({ name: job.form.name, path: job.form.firmwarePath, input: patched });
    }
    await editor.replaceSections(output, replacements);
    return output;
  }

  async #activePatches(context: BuildContext, sct: SctTool): Promise<PatchJob[]> {
    const jobs: PatchJob[] = [];
    for (const form of context.profile.forms) {
      const patch = resolveProfilePath(
        context.boardDir,
        context.profile.sct.patchPattern,
        { form: form.name },
      );
      if (await sct.hasChanges(patch)) jobs.push({ form, patch });
    }
    return jobs;
  }
}
