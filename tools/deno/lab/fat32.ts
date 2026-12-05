// Minimal, spec-compliant MBR + FAT32 raw disk image builder (8.3 root files).
// Used by `lab:bios-flash` to serve a zero-touch UEFI Shell flash drive over
// BMC Native Virtual Media without requiring root, mount, or mtools.

export interface Fat32FileEntry {
  /** 8.3 uppercase filename (e.g. "AFUEFI64.EFI", "BIOS.ROM", "STARTUP.NSH"). */
  name: string;
  data: Uint8Array;
}

const SECTOR_SIZE = 512;
const PART_START_LBA = 2048; // 1 MiB alignment
const RESERVED_SECTORS = 32;
const NUM_FATS = 2;

function encode83Name(name: string): Uint8Array {
  const upper = name.toUpperCase();
  const dot = upper.indexOf('.');
  const base = dot >= 0 ? upper.slice(0, dot) : upper;
  const ext = dot >= 0 ? upper.slice(dot + 1) : '';
  if (
    base.length < 1 || base.length > 8 || ext.length > 3 ||
    !/^[A-Z0-9_$-]+$/.test(base) || (ext.length > 0 && !/^[A-Z0-9_$-]+$/.test(ext))
  ) {
    throw new Error(`Invalid 8.3 FAT filename: "${name}"`);
  }
  const out = new Uint8Array(11).fill(0x20);
  for (let i = 0; i < base.length; i++) out[i] = base.charCodeAt(i);
  for (let i = 0; i < ext.length; i++) out[8 + i] = ext.charCodeAt(i);
  return out;
}

export function buildFat32Image(
  files: readonly Fat32FileEntry[],
  volumeLabel = 'IMB760FLASH',
): Uint8Array<ArrayBuffer> {
  if (files.length === 0) throw new Error('FAT32 image requires at least one file');

  // FAT32 requires >= 65525 clusters to be recognized strictly as FAT32 by UEFI FAT drivers.
  // With 1-sector (512B) clusters, 65536 clusters = 32 MiB; for 33+ MiB ROMs, 65536 clusters * 512B = 32 MiB isn't enough,
  // while 70000 clusters * 512B = ~35.8 MiB? Wait: let's compute exact sectorsPerCluster so clusterCount >= 65536!
  // Let's use 1 sector/cluster (512B) so a ~36-40 MiB image naturally has > 72,000 clusters (>= 65525)!
  const spc = 1;
  const clusterBytes = SECTOR_SIZE * spc;

  const totalFileClusters = files.reduce(
    (sum, f) => sum + Math.max(1, Math.ceil(f.data.length / clusterBytes)),
    0,
  );
  // 1 cluster for root directory (16 entries * 32B = 512B), plus safety headroom, min 66000 clusters for strict FAT32.
  const rootDirClusters = Math.max(1, Math.ceil(((files.length + 2) * 32) / clusterBytes));
  const dataClusters = Math.max(66_000, rootDirClusters + totalFileClusters + 2048);

  const fatEntries = dataClusters + 2;
  const sectorsPerFat = Math.ceil((fatEntries * 4) / SECTOR_SIZE);
  const partSectors = RESERVED_SECTORS + NUM_FATS * sectorsPerFat + dataClusters * spc;
  const totalSectors = PART_START_LBA + partSectors;

  const img = new Uint8Array(totalSectors * SECTOR_SIZE);
  const view = new DataView(img.buffer);

  // --- Sector 0: MBR with single FAT32 LBA (0x0C) partition ---
  const partEntry = 446;
  img[partEntry + 0] = 0x80; // bootable
  img[partEntry + 4] = 0x0c; // FAT32 LBA
  view.setUint32(partEntry + 8, PART_START_LBA, true);
  view.setUint32(partEntry + 12, partSectors, true);
  img[510] = 0x55;
  img[511] = 0xaa;

  // --- Partition Boot Sector (BPB) at PART_START_LBA ---
  const bpbOff = PART_START_LBA * SECTOR_SIZE;
  img[bpbOff + 0] = 0xeb;
  img[bpbOff + 1] = 0x58;
  img[bpbOff + 2] = 0x90;
  img.set(new TextEncoder().encode('MSDOS5.0'), bpbOff + 3);
  view.setUint16(bpbOff + 11, SECTOR_SIZE, true); // BytesPerSec
  img[bpbOff + 13] = spc; // SecPerClus
  view.setUint16(bpbOff + 14, RESERVED_SECTORS, true); // RsvdSecCnt
  img[bpbOff + 16] = NUM_FATS; // NumFATs
  view.setUint16(bpbOff + 17, 0, true); // RootEntCnt (0 for FAT32)
  view.setUint16(bpbOff + 19, 0, true); // TotSec16
  img[bpbOff + 21] = 0xf8; // Media (fixed disk)
  view.setUint16(bpbOff + 22, 0, true); // FATSz16
  view.setUint16(bpbOff + 24, 63, true); // SecPerTrk
  view.setUint16(bpbOff + 26, 255, true); // NumHeads
  view.setUint32(bpbOff + 28, PART_START_LBA, true); // HiddSec
  view.setUint32(bpbOff + 32, partSectors, true); // TotSec32
  view.setUint32(bpbOff + 36, sectorsPerFat, true); // FATSz32
  view.setUint16(bpbOff + 40, 0, true); // ExtFlags
  view.setUint16(bpbOff + 42, 0, true); // FSVer
  view.setUint32(bpbOff + 44, 2, true); // RootClus = 2
  view.setUint16(bpbOff + 48, 1, true); // FSInfo = sector 1
  view.setUint16(bpbOff + 50, 6, true); // BkBootSec = sector 6
  img[bpbOff + 64] = 0x80; // DrvNum
  img[bpbOff + 66] = 0x29; // BootSig
  view.setUint32(bpbOff + 67, 0x20260760, true); // VolID
  const labelBytes = new TextEncoder().encode(volumeLabel.toUpperCase().padEnd(11, ' ').slice(0, 11));
  img.set(labelBytes, bpbOff + 71);
  img.set(new TextEncoder().encode('FAT32   '), bpbOff + 82);
  img[bpbOff + 510] = 0x55;
  img[bpbOff + 511] = 0xaa;

  // Backup boot sector at partition sector 6
  img.set(img.subarray(bpbOff, bpbOff + SECTOR_SIZE), (PART_START_LBA + 6) * SECTOR_SIZE);

  // --- FAT tables ---
  const fat0Off = (PART_START_LBA + RESERVED_SECTORS) * SECTOR_SIZE;
  const fat1Off = (PART_START_LBA + RESERVED_SECTORS + sectorsPerFat) * SECTOR_SIZE;
  const dataOff = (PART_START_LBA + RESERVED_SECTORS + NUM_FATS * sectorsPerFat) * SECTOR_SIZE;

  const setFat = (cluster: number, value: number) => {
    view.setUint32(fat0Off + cluster * 4, value >>> 0, true);
    view.setUint32(fat1Off + cluster * 4, value >>> 0, true);
  };

  setFat(0, 0x0ffffff8);
  setFat(1, 0x0fffffff);

  // Allocate root directory clusters starting at cluster 2
  for (let i = 0; i < rootDirClusters; i++) {
    const cl = 2 + i;
    setFat(cl, i + 1 < rootDirClusters ? cl + 1 : 0x0fffffff);
  }
  let nextCluster = 2 + rootDirClusters;

  const clusterOffset = (cluster: number) => dataOff + (cluster - 2) * clusterBytes;

  // Write volume label entry + file entries into root directory
  let dirPos = clusterOffset(2);
  img.set(labelBytes, dirPos);
  img[dirPos + 11] = 0x08; // ATTR_VOLUME_ID
  dirPos += 32;

  for (const file of files) {
    const name83 = encode83Name(file.name);
    const numClusters = file.data.length === 0 ? 0 : Math.ceil(file.data.length / clusterBytes);
    const startCluster = numClusters > 0 ? nextCluster : 0;

    for (let i = 0; i < numClusters; i++) {
      const cl = nextCluster++;
      setFat(cl, i + 1 < numClusters ? cl + 1 : 0x0fffffff);
      const srcStart = i * clusterBytes;
      const srcEnd = Math.min(file.data.length, srcStart + clusterBytes);
      img.set(file.data.subarray(srcStart, srcEnd), clusterOffset(cl));
    }

    img.set(name83, dirPos);
    img[dirPos + 11] = 0x20; // ATTR_ARCHIVE
    view.setUint16(dirPos + 20, (startCluster >>> 16) & 0xffff, true); // FstClusHI
    view.setUint16(dirPos + 26, startCluster & 0xffff, true); // FstClusLO
    view.setUint32(dirPos + 28, file.data.length, true); // FileSize
    dirPos += 32;
  }

  // --- FSInfo Sector at partition sector 1 (and backup at sector 7) ---
  const freeClusters = dataClusters - (nextCluster - 2);
  const fsInfoOff = (PART_START_LBA + 1) * SECTOR_SIZE;
  view.setUint32(fsInfoOff + 0, 0x41615252, true); // LeadSig
  view.setUint32(fsInfoOff + 484, 0x61417272, true); // StrucSig
  view.setUint32(fsInfoOff + 488, freeClusters, true); // Free_Count
  view.setUint32(fsInfoOff + 492, nextCluster, true); // Nxt_Free
  view.setUint32(fsInfoOff + 508, 0xaa550000, true); // TrailSig
  img.set(img.subarray(fsInfoOff, fsInfoOff + SECTOR_SIZE), (PART_START_LBA + 7) * SECTOR_SIZE);

  return img;
}
