# 角色卡（v1）

角色卡把 AI 人格、桌宠形象与情绪动作绑定为一个可切换的整体。AI 服务、platform
与 pet 读取同一份 JSON 契约；字段或校验规则变化必须同时更新三端与本文档。

- 配置位置：`config.toml` 的可选 `[character] card`。
- 未配置角色卡时保持 2026-12-06 之前的行为：内置“灵伴”人格 + `platform.json`
  选择的形象 + 不播放情绪动作。
- 通信协议 v0.1 不变：人格仍由服务端决定，客户端不能通过消息覆盖。

## 目录结构

导入后的角色卡自包含在用户数据目录：

```text
%LOCALAPPDATA%\DesktopPet\characters\<id>\
  card.json
  persona.md          # 可选：prompt_file 指向的文件
  appearance\         # appearance 指向的目录
    idle\frame_00.png
    walk\frame_00.png
    drag\frame_00.png
    happy\...         # 可选，情绪动作
    sad\...
    curious\...
```

`characters` 下的每个子目录是一张卡；platform 扫描 `<子目录>\card.json`。

## 配置

```toml
[character]
# 可选。绝对路径，或相对 config.toml 所在目录。
card = "characters/lingban/card.json"
```

- 省略整个 `[character]` 或没有该表时使用内置角色。
- 只允许 `card` 一个字段；未知字段会导致启动失败。
- 相对路径以 `config.toml` 的父目录为基准；必须是存在的普通文件。
- Windows 路径建议使用正斜杠或 TOML 单引号字面量。

## card.json

```json
{
  "schema_version": 1,
  "id": "lingban",
  "version": "1",
  "name": "灵伴",
  "prompt_file": "persona.md",
  "appearance": "appearance",
  "emotion_actions": {
    "neutral": "idle",
    "happy": "happy",
    "sad": "sad",
    "curious": "curious"
  }
}
```

| 字段 | 必填 | 说明 |
| --- | --- | --- |
| `schema_version` | 是 | 必须为整数 `1`；`true`、`1.0`、`"1"` 都无效 |
| `id` | 是 | `^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$`；导入时用作目录名；不能是 Windows 保留名（CON、NUL、COM1 等） |
| `version` | 是 | 非空，≤64 个字符，不含控制字符；写入会话快照 |
| `name` | 是 | 非空，≤64 个字符，不含控制字符；用于窗口标题与气泡说话人 |
| `system_prompt` | 二选一 | 内联 system 提示词 |
| `prompt_file` | 二选一 | 相对角色卡目录的 UTF-8 文本文件 |
| `appearance` | 是 | 相对角色卡目录的素材目录；必须存在且至少一个动作子目录含 `.png` |
| `emotion_actions` | 否 | 情绪到动作目录名的映射；缺省值见下 |

`system_prompt` 与 `prompt_file` 必须且只能提供一个。提示词去掉首尾空白后不能为空，
不能包含 NUL；卡文件与提示词文件各不超过 256 KiB。

`appearance` 与 `prompt_file` 必须是相对路径，解析后必须仍位于角色卡目录内
（拒绝 `..` 与指向目录外的符号链接）。

### 情绪动作

默认映射：

| 情绪 | 动作 |
| --- | --- |
| `neutral` | `idle` |
| `happy` | `happy` |
| `sad` | `sad` |
| `curious` | `curious` |

- 键只能是上述四种协议情绪；未知键视为卡无效。
- 值必须是单个路径段，匹配 `^[A-Za-z0-9._-]{1,64}$`，不能是 `.` 或 `..`。
- 动作目录不存在或动作没有可用帧时，运行期回退 `idle`，不阻塞启动。
- 服务端在 `done` 前发送 `emotion` 帧；pet 在回复结束后播放对应动作一个片段
  （0.5–5 秒），然后回到 `idle`/溜达。

## 加载与优先级

**AI 服务**

1. `--character-card <绝对路径>`（开发调试覆盖）
2. `config.toml` 的 `[character].card`
3. 内置人格 `src/ai_service/resources/persona/default.md`

命令行覆盖存在时，配置中的卡只校验结构，不要求存在/可读。

**platform**

1. 配置中的卡有效：卡的形象与情绪映射生效，`platform.json` 的 `pet` 不再参与。
2. 未配置或卡无效：回退旧行为（`platform.json` 的 `pet` / 内置 `assets`）。
3. 卡无效时设置界面显示错误，允许重新选择或导入。

## 切换与重启

- 服务启动时加载一次人格，不热更新。
- platform 保存设置后：
  - 模型/日志配置或人格内容变化 → 重启 AI 服务；
  - 无卡模式下形象变化，或角色卡/形象素材变化 → 重启 pet；
  - 只改模型/密钥不打断 pet。
- 服务重启会清空内存会话；客户端用原 `session_id` 重连时按新角色新建会话。
- 外部手动修改 `config.toml` 或卡文件后需重启 platform；设置窗口打开期间的
  外部修改会沿用现有“拒绝覆盖”保护。

## 导入

platform 设置界面的“导入角色卡…”：

1. 选择包含 `card.json` 的文件夹。
2. 校验卡结构、`appearance`、提示词与路径归属。
3. 复制到 `characters\<id>`（先写临时目录，复验后替换）；同 `id` 会询问是否覆盖。
4. 保存后写入 `[character].card` 并按需重启服务和桌宠。

导入限制：拒绝符号链接/重解析点，单卡不超过 200 MiB、10000 个文件。

## 错误与回退

- 配置中的卡缺失/无效：AI 服务启动失败，错误包含卡路径与具体字段。
- 卡内容问题（JSON 语法、缺字段、越界路径、空提示词、超预算等）：启动失败。
- 人格提示词本身放不进上下文预算：启动失败，提示估算 token 与预算。
- 运行期动作缺失：回退 `idle`，不退出。

## 验证

- Python：`python -m unittest discover -s tests`（含 `tests/test_character.py`、
  `tests/test_config.py`、`tests/test_app_lifecycle.py`）。
- C++：Windows 下 `ctest` 的 `character_tests`、`settings_tests`；
  `src/platform/tests/test_settings_interop.py` 验证 TOML 跨语言往返。
