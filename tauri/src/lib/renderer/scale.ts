export const scaleKey = "lingban.pet.scale";
export const scales = [50, 75, 100, 125, 150] as const;
export type Scale = typeof scales[number];

export function parseScale(value: unknown): Scale {
  return scales.find(item => item === Number(value)) ?? 100;
}

export function canvasPoint(x: number, y: number, bounds: DOMRectReadOnly, size: number) {
  return [(x - bounds.left) * size / bounds.width, (y - bounds.top) * size / bounds.height] as const;
}
