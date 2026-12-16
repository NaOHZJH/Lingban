// Internal contract of pixi-live2d-display 0.4.0. Keep overrides local to one Cubism draw.
type Mesh = [number, number, number, Uint16Array, Float32Array, Float32Array, number, number, boolean];
type Renderer = {
  drawMesh(...mesh: Mesh): void;
  isCulling(): boolean;
  setIsCulling(value: boolean): void;
  getClippingContextBufferForMask(): unknown;
  getClippingContextBufferForDraw(): unknown;
  setClippingContextBufferForDraw(value: unknown): void;
};

export function createBatch(target: unknown) {
  const r = target as Renderer;
  if (!r || ![r.drawMesh, r.isCulling, r.setIsCulling, r.getClippingContextBufferForMask,
    r.getClippingContextBufferForDraw, r.setClippingContextBufferForDraw].every(fn => typeof fn === "function")) {
    return (draw: () => void) => draw();
  }
  const parts: Mesh[] = [];
  let indices = 0, vertices = 0, cull = false;
  let ix = new Uint16Array(0), pos = new Float32Array(0), uv = new Float32Array(0);
  const original = r.drawMesh;
  function clear() {
    parts.length = indices = vertices = 0;
  }
  function flush() {
    const first = parts[0];
    if (!first) return;
    const savedCull = r.isCulling();
    const savedClip = r.getClippingContextBufferForDraw();
    r.setIsCulling(cull);
    r.setClippingContextBufferForDraw(null);
    try {
      if (parts.length === 1) return original.call(r, ...first);
      if (ix.length < indices) ix = new Uint16Array(indices);
      if (pos.length < vertices * 2) {
        pos = new Float32Array(vertices * 2);
        uv = new Float32Array(vertices * 2);
      }
      let i = 0, v = 0;
      for (const part of parts) {
        for (let j = 0; j < part[1]; j++) ix[i++] = part[3][j] + v;
        pos.set(part[4], v * 2);
        uv.set(part[5], v * 2);
        v += part[2];
      }
      original.call(r, first[0], indices, vertices, ix.subarray(0, indices),
        pos.subarray(0, vertices * 2), uv.subarray(0, vertices * 2), first[6], first[7], first[8]);
    } finally {
      clear();
      r.setIsCulling(savedCull);
      r.setClippingContextBufferForDraw(savedClip);
    }
  }
  function queue(...mesh: Mesh) {
    // Cubism emits the mask pass before the color pass.
    if (r.getClippingContextBufferForMask() || r.getClippingContextBufferForDraw() ||
        mesh[4].length !== mesh[2]*2 || mesh[5].length !== mesh[2]*2) {
      flush();
      return original.call(r, ...mesh);
    }
    const first = parts[0];
    if (first && (cull !== r.isCulling() || vertices + mesh[2] > 65535 ||
        first[0] !== mesh[0] || first[6] !== mesh[6] || first[7] !== mesh[7] || first[8] !== mesh[8])) flush();
    cull = r.isCulling();
    parts.push(mesh);
    vertices += mesh[2];
    indices += mesh[1];
  }
  return (draw: () => void) => {
    r.drawMesh = queue;
    try {
      draw();
      flush();
    } finally {
      r.drawMesh = original;
      clear();
    }
  };
}
