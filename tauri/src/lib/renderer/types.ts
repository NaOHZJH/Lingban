import type { Scale } from "./scale";
import type { Character } from "./catalog";

declare const __CHARACTERS__: Character[];
export const characters = __CHARACTERS__;
export const selectionKey = "lingban.character";
export type Emotion = "happy" | "neutral" | "sad" | "curious";
export type Status = { scale: Scale; id: string; loading: boolean; error: string };
export const size = 320;

export interface PetRenderer {
  canvas: HTMLCanvasElement;
  render(now: number): Promise<void>;
  frameInterval?(now: number): number;
  play(action: "click" | "drag", x?: number, y?: number): void;
  emotion(value: Emotion): void;
  // Return true when hit testing requires a fresh frame before the next tick.
  focus(x: number, y: number): boolean | void;
  hitTest(x: number, y: number): boolean;
  destroy(): void;
}
