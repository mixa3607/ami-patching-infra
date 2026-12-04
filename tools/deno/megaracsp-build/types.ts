import type { MegaracProfile } from './profile.ts';

export interface MegaracBuildContext {
  repoRoot: string;
  firmwareDir: string;
  buildDir: string;
  workDir: string;
  baselinePath: string;
  partitionsTablePath: string;
  payloadsDir: string;
  payloadLoopBinary: string;
  version: string;
  releaseDigits: string;
  mac: string;
  profile: MegaracProfile;
  outputs: {
    ubootEnv?: string;
    firmwareInfo?: string;
    configPartitions?: ReadonlyMap<string, string>;
    payloadSlot?: string;
    rootFs?: string;
    finalImage?: string;
  };
}
