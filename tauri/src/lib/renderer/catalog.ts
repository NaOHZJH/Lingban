export type Character = { id: string; kind: "sprite" | "live2d"; label: string };

export function catalog(files: string[]): Character[] {
  const entries: Character[] = [];
  for (const file of files.sort()) {
    const [folder, name, nested] = file.split("/");
    if (!folder || folder.startsWith(".") || folder === "_runtime" || !name || nested !== undefined) continue;
    const id = "/" + encodeURIComponent(folder) + "/" + encodeURIComponent(name);
    if (name === "frames.json") entries.push({ id, kind: "sprite", label: folder + " · PNG" });
    if (name.endsWith(".model3.json")) {
      entries.push({ id, kind: "live2d", label: folder + " · " + name.slice(0, -12) + " · Live2D" });
    }
  }
  return entries;
}

export function assetPath(manifest: string, path: string) {
  const parts = path.split("/").filter(part => part !== ".");
  if (!parts.length || parts.some(part => !part || part === ".." || /[:\\%?#]/.test(part))) {
    throw Error("角色资源必须使用目录内的相对路径");
  }
  return manifest.slice(0, manifest.lastIndexOf("/") + 1) + parts.map(encodeURIComponent).join("/");
}

export function idleAction(actions: Record<string, string[]>) {
  const idle = ["idle", "rest", "walk", "drag"].find(name => actions[name]?.length);
  if (!idle) throw Error("没有可用的待机动作");
  return idle;
}
