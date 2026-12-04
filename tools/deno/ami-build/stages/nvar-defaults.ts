import { join } from '@std/path';
import type { Stage } from '@imb760/lib';
import { resolveProfilePath } from '../profile.ts';
import { IfrExtractor } from '../tools/ifr-extractor.ts';
import { type NvarPatch, NvarTool } from '../tools/nvar.ts';
import type { FirmwareExtraction } from '../tools/uefitool-ne.ts';
import { UefiToolNe } from '../tools/uefitool-ne.ts';
import { type FirmwareReplacement, UefiToolOe } from '../tools/uefitool-oe.ts';
import type { BuildContext } from '../types.ts';

interface PatchJob {
  form: BuildContext['profile']['forms'][number];
  patch: string;
  store: BuildContext['profile']['nvarDefaults']['stores'][number];
}

export class NvarDefaultsStage implements Stage<BuildContext> {
  readonly name = 'nvar-defaults';
  readonly dependencies = ['logos'] as const;

  async run(context: BuildContext): Promise<string> {
    if (!context.currentRom) throw new Error('nvar-defaults requires a logo-patched ROM');

    const output = join(context.buildDir, '30-nvar-defaults.rom');
    const workDir = join(context.buildDir, 'work/nvar-defaults');
    const extractedDir = join(workDir, 'extracted');
    const reader = new UefiToolNe(context);
    const ifrExtractor = new IfrExtractor(context);
    const nvar = new NvarTool(context);
    const editor = new UefiToolOe(context);
    const jobs = await this.#activePatches(context, nvar);

    console.log(`Patching NVAR defaults in ${context.currentRom} -> ${output}`);
    await Deno.copyFile(context.currentRom, output);
    if (jobs.length === 0) return output;

    const stores = context.profile.nvarDefaults.stores.filter((store) =>
      jobs.some((job) => job.store.name === store.name)
    );
    const forms = context.profile.forms.filter((form) => jobs.some((job) => job.form.name === form.name));
    const storeFiles = new Map(stores.map((store) => [
      store.name,
      join(extractedDir, 'defaults', `${store.name}.bin`),
    ]));
    const formFiles = new Map(forms.map((form) => [
      form.name,
      join(extractedDir, 'forms', `${form.name}.sct`),
    ]));
    const extractions: FirmwareExtraction[] = [
      ...stores.map((store) => ({
        path: store.firmwarePath,
        output: storeFiles.get(store.name)!,
        mode: 'body' as const,
      })),
      ...forms.map((form) => ({
        path: form.firmwarePath,
        output: formFiles.get(form.name)!,
        mode: 'section' as const,
      })),
    ];
    await reader.extract(output, extractedDir, extractions);

    const ifrFiles = new Map<string, string>();
    for (const form of forms) {
      ifrFiles.set(form.name, await ifrExtractor.extractJson(formFiles.get(form.name)!));
    }

    const replacements: FirmwareReplacement[] = [];
    for (const store of stores) {
      const patches: NvarPatch[] = jobs
        .filter((job) => job.store.name === store.name)
        .map((job) => ({
          form: job.form.name,
          ifr: ifrFiles.get(job.form.name)!,
          patch: job.patch,
        }));
      const patched = await nvar.applyPatches(
        storeFiles.get(store.name)!,
        patches,
        join(workDir, 'patched', store.name),
      );
      replacements.push({ name: store.name, path: store.firmwarePath, input: patched });
    }

    await editor.replaceBodies(output, replacements);
    return output;
  }

  async #activePatches(context: BuildContext, nvar: NvarTool): Promise<PatchJob[]> {
    const jobs: PatchJob[] = [];
    for (const store of context.profile.nvarDefaults.stores) {
      for (const form of context.profile.forms) {
        const patch = resolveProfilePath(
          context.boardDir,
          context.profile.nvarDefaults.patchPattern,
          { form: form.name, store: store.name },
        );
        if (await nvar.hasChanges(patch)) jobs.push({ form, patch, store });
      }
    }
    return jobs;
  }
}
