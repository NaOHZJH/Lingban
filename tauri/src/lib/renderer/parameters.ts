import type { Cubism4InternalModel } from "pixi-live2d-display/cubism4";

// 部分 model3 模型仍沿用旧版参数 ID。模型同时提供新旧 ID 时优先保留原绑定。
export function parameterId(ids: ReadonlySet<string>, id: string): string {
  if (ids.has(id)) return id;
  const legacy = id.replace(/([a-z])([A-Z])/g, "$1_$2").toUpperCase();
  return ids.has(legacy) ? legacy : id;
}

export function bindParameters(model: Cubism4InternalModel) {
  const ids = new Set<string>(model.coreModel.getModel().parameters.ids);
  for (const key of [
    "idParamAngleX", "idParamAngleY", "idParamAngleZ", "idParamBodyAngleX",
    "idParamEyeBallX", "idParamEyeBallY", "idParamBreath",
  ] as const) {
    model[key] = parameterId(ids, model[key]);
  }
  // Pixi 初始化时已将参数名复制到呼吸曲线中。
  for (const curve of model.breath.getParameters()) {
    if (curve.parameterId) curve.parameterId = parameterId(ids, curve.parameterId);
  }
}
