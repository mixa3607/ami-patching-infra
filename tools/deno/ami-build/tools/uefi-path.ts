import { z } from 'zod';

const index = z.number().int().nonnegative().optional();
const guid = z.string().regex(/^[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}$/i);

export const uefiPathSchema = z.array(z.discriminatedUnion('kind', [
  z.strictObject({ kind: z.literal('region'), subtype: z.string().min(1), index }),
  z.strictObject({
    kind: z.literal('volume'),
    fsGuid: guid,
    subtype: z.string().min(1).optional(),
    index,
  }),
  z.strictObject({
    kind: z.literal('file'),
    guid,
    subtype: z.string().min(1).optional(),
    index,
  }),
  z.strictObject({ kind: z.literal('section'), subtype: z.string().min(1), index }),
])).min(1);

export type UefiPath = z.infer<typeof uefiPathSchema>;
