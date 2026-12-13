import { execFileSync } from "node:child_process";
import { chmodSync, copyFileSync, existsSync, mkdirSync } from "node:fs";
import { homedir } from "node:os";
import { delimiter, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const root = fileURLToPath(new URL("../../", import.meta.url));
const windows = process.platform === "win32";
const python = join(root, ".venv", windows ? "Scripts/python.exe" : "bin/python");
const suffix = windows ? ".exe" : "";
const cargoHome = process.env.CARGO_HOME || join(homedir(), ".cargo");
process.env.PATH += delimiter + join(cargoHome, "bin");

if (!existsSync(python)) {
  console.error(`缺少项目虚拟环境：${python}`);
  process.exit(1);
}

const triple = execFileSync("rustc", ["--print", "host-tuple"], {
  encoding: "utf8",
}).trim();
const dist = resolve(root, "build/sidecar-dist");
execFileSync(python, [
  "-m", "PyInstaller", "packaging/ai_service.spec",
  "--distpath", dist,
  "--workpath", "build/sidecar-work",
  "--clean", "--noconfirm",
], { cwd: root, stdio: "inherit" });

const binaries = join(root, "tauri/src-tauri/binaries");
const target = join(binaries, `ai_service-${triple}${suffix}`);
mkdirSync(binaries, { recursive: true });
copyFileSync(join(dist, `ai_service${suffix}`), target);
if (!windows) chmodSync(target, 0o755);
console.log(`sidecar: ${target}`);
