import type { Profile } from './profile.ts';

export interface CompletedStage {
  name: string;
  rom: string;
  sha256: string;
}

export interface BuildContext {
  amiDir: string;
  boardDir: string;
  buildDir: string;
  completed: CompletedStage[];
  currentRom: string | undefined;
  inputRom: string;
  profile: Profile;
  repoRoot: string;
  version: string;
}
