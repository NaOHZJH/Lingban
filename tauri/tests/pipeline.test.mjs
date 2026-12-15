import assert from "node:assert/strict";
import test from "node:test";
import { install } from "./pipeline.mjs";

function simulate(sequence) {
  const calls = [];
  let cull = false, clip = null, mask = null;
  const renderer = {
    isCulling: () => cull,
    setIsCulling(value) { cull = value; },
    getClippingContextBufferForMask: () => mask,
    getClippingContextBufferForDraw: () => clip,
    setClippingContextBufferForDraw(value) { clip = value; },
    drawMesh(texture, count, vertices, indices, positions, uvs, opacity, blend, invert) {
      calls.push({ cull, clip, mask, texture, count, vertices, indices, positions, uvs, opacity, blend, invert });
      clip = mask = null;
    },
  };
  const internalModel = {
    renderer, coreModel: { update() {} }, update() {},
    draw() {
      for (const part of sequence) {
        cull = part.cull ?? false;
        clip = part.clip ?? null;
        mask = part.mask ?? null;
        const n = part.n ?? 3;
        const coords = new Float32Array(n * 2).fill(part.x ?? 0);
        renderer.drawMesh(part.texture ?? 1, 3, n, new Uint16Array([0,1,2]), coords, coords,
          part.opacity ?? 1, part.blend ?? 0, part.invert ?? false);
      }
    },
  };
  const probe = install({ internalModel }, { renderer: { render: () => internalModel.draw() } });
  probe.set("batch");
  probe.render();
  return calls;
}

test("相邻网格保留顶点顺序并按顶点数偏移索引", () => {
  const calls = simulate([{ n: 4, x: 1 }, { x: 2 }, { x: 3 }]);
  assert.equal(calls.length, 1);
  assert.equal(calls[0].vertices, 10);
  assert.deepEqual([...calls[0].indices], [0,1,2,4,5,6,7,8,9]);
  for (const field of ["positions", "uvs"]) {
    assert.deepEqual([...calls[0][field]], [...Array(8).fill(1), ...Array(6).fill(2), ...Array(6).fill(3)]);
  }
});

test("不同状态和裁剪边界不合并，不跨越中间网格重排", () => {
  for (const part of [{ texture: 2 }, { opacity: .5 }, { blend: 1 }, { invert: true },
    { cull: true }, { clip: {} }]) {
    const calls = simulate([{}, {}, part, {}, {}]);
    assert.deepEqual(calls.map(c => c.vertices), [6, 3, 6]);
    for (const [key, value] of Object.entries(part)) assert.equal(calls[1][key], value);
  }
  assert.equal(simulate([{mask: {}}, {mask: {}}, {}, {}]).length, 3);
  assert.equal(simulate([{n: 65533}, {}]).length, 2);
});
