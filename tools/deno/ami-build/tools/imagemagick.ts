import { dirname } from 'node:path';
import { requireFile, run } from './command.ts';

export type ImageAnchor =
  | 'topLeft'
  | 'top'
  | 'topRight'
  | 'left'
  | 'center'
  | 'right'
  | 'bottomLeft'
  | 'bottom'
  | 'bottomRight';

export interface TextOverlay {
  anchor: ImageAnchor;
  color: string;
  font: string;
  fontSize: number;
  offset: { x: number; y: number };
  text: string;
}

const gravity: Record<ImageAnchor, string> = {
  topLeft: 'NorthWest',
  top: 'North',
  topRight: 'NorthEast',
  left: 'West',
  center: 'Center',
  right: 'East',
  bottomLeft: 'SouthWest',
  bottom: 'South',
  bottomRight: 'SouthEast',
};

export class ImageMagick {
  async annotateBmpV3(source: string, output: string, overlay: TextOverlay): Promise<void> {
    await requireFile(source, 'logo source');
    await Deno.mkdir(dirname(output), { recursive: true });

    await run('convert', [
      source,
      '-gravity',
      gravity[overlay.anchor],
      '-pointsize',
      String(overlay.fontSize),
      '-fill',
      overlay.color,
      '-font',
      overlay.font,
      '-annotate',
      geometry(overlay.offset),
      overlay.text,
      `BMP3:${output}`,
    ]);
    await requireFile(output, 'rendered BMP3 image');
  }
}

function geometry(offset: { x: number; y: number }): string {
  const coordinate = (value: number) => value < 0 ? String(value) : `+${value}`;
  return `${coordinate(offset.x)}${coordinate(offset.y)}`;
}
