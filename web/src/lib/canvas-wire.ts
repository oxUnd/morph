import { z } from "zod";
import type { CanvasResponse } from "./canvas";
import type { CanvasDelta } from "./canvas-operations";
import type { CanvasPresence, CanvasResource } from "./canvas-resources";
import type { TextStates, TextUpdates } from "./canvas-text";

const id = z.string().min(1).max(200);
const coord = z.number().min(-100000).max(100000);
const extent = z.number().positive().max(100000);
export const awareness = z.object({
  selected: z.array(id).max(100),
  cursor: z.object({ x: coord, y: coord }).optional(),
  drag: z
    .array(z.object({ id, x: coord, y: coord, width: extent, height: extent }))
    .max(300)
    .optional(),
});
export type Awareness = z.infer<typeof awareness>;
export type Peer = CanvasResource<CanvasPresence>;
export interface Commit {
  type: "commit";
  sender: string;
  id: string;
  base: string;
  revision: string;
  seq: number;
  delta: CanvasDelta;
  updates: TextUpdates;
}
export type Metadata = Omit<CanvasResponse, "nodes">;
export type ServerMessage =
  | { type: "snapshot"; client: string; board: CanvasResponse; states: TextStates; epoch: string }
  | {
      type: "ready";
      client: string;
      meta: Metadata;
      epoch: string;
      revision: string;
      states?: TextStates;
    }
  | { type: "meta"; meta: Metadata }
  | Commit
  | { type: "rejected"; id: string; status: number }
  | { type: "peer"; peer: Peer }
  | { type: "left"; id: string };
export const hello = z.object({
  type: z.literal("join"),
  session: z.string().regex(/^[\w-]{1,200}$/),
  token: z
    .string()
    .min(1)
    .max(4096)
    .regex(/^[!-~]+$/),
  revision: id,
  seq: z.number().int().nonnegative(),
  epoch: z.string().max(100),
});
export const editRequest = z.object({
  type: z.literal("edit"),
  id: z.string().uuid(),
  base: id,
  seq: z.number().int().nonnegative(),
  delta: z.record(z.string(), z.unknown()),
});
