import assert from "node:assert/strict";
import test from "node:test";
import { parameterId } from "../src/lib/renderer/parameters.ts";
import { catalog, assetPath, idleAction } from "../src/lib/renderer/catalog.ts";

test("目录同时包含 PNG 和多个模型时保留每个可选入口", () => {
  const result = catalog(["鱼 A/b.model3.json", "鱼 A/a.model3.json", "鱼 A/frames.json",
    "鱼 A/motions/test.motion3.json", "_runtime/core.model3.json", "fish/x.moc3"]);
  assert.deepEqual(result.map(item => item.kind), ["live2d", "live2d", "sprite"]);
  assert.equal(result[0].label, "鱼 A · a · Live2D");
  assert.equal(result[0].id, "/%E9%B1%BC%20A/a.model3.json");
  assert.equal(assetPath(result[0].id, "./纹 理/a.png"), "/%E9%B1%BC%20A/%E7%BA%B9%20%E7%90%86/a.png");
});

test("引用限制在本地角色目录", () => {
  for (const path of ["../x", "/x", "file:///x", "https://x", "..\\x", "%2e%2e/x", "//x"]) {
    assert.throws(() => assetPath("/a/m.model3.json", path));
  }
});

test("动作回退顺序与鱼角色兼容", () => {
  assert.equal(idleAction({ idle: ["1"], rest: ["2"] }), "idle");
  assert.equal(idleAction({ idle: [], rest: ["1"], walk: ["2"] }), "rest");
  assert.equal(idleAction({ drag: ["1"] }), "drag");
  assert.throws(() => idleAction({ idle: [] }));
});

test("旧模型的视线、头部和呼吸参数兼容，已有标准参数优先", () => {
  const ids = new Set(["PARAM_EYE_BALL_X", "PARAM_ANGLE_Y", "PARAM_BREATH"]);
  assert.equal(parameterId(ids, "ParamEyeBallX"), "PARAM_EYE_BALL_X");
  assert.equal(parameterId(ids, "ParamAngleY"), "PARAM_ANGLE_Y");
  assert.equal(parameterId(ids, "ParamBreath"), "PARAM_BREATH");
  assert.equal(parameterId(ids, "ParamBodyAngleX"), "ParamBodyAngleX");
  ids.add("ParamEyeBallX");
  assert.equal(parameterId(ids, "ParamEyeBallX"), "ParamEyeBallX");
});

test("五档缩放共用模型坐标，异常偏好恢复默认", async () => {
  const { scales, parseScale, canvasPoint } = await import("../src/lib/renderer/scale.ts");
  for (const scale of scales) {
    assert.equal(parseScale(String(scale)), scale);
    const width = 320 * scale / 100;
    const rect = { left: 20, top: 30, width, height: width };
    assert.deepEqual(canvasPoint(20 + width / 4, 30 + width / 2, rect, 320), [80, 160]);
  }
  for (const raw of [null, "", "bad", 55, 999]) assert.equal(parseScale(raw), 100);
});
