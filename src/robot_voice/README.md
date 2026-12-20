# Lingban 方波拟声

将 UTF-8 文字转成带声调、重音和停顿的机械音。由命令行写出单声道 PCM16 WAV。音高近似表示语言节奏，同一声调和主元音的不同字可能听起来一样。

Windows 桌宠在 AI 回复正常结束后，在后台合成整条回复，通过 waveOut 分块播放 PCM，无需运行命令行工具或写入 WAV 文件。桌宠启用两级 2.5 kHz 一阶低通滤波，减弱方波的高频谐波。命令行默认保留原始方波。发送新消息会停止上一段语音。取消、报错或断线时不播放未完成的回复。

## 直接使用

在 `src/robot_voice` 下执行以下命令。编译只需要支持 C++20 的 Clang 和目标平台的标准库。Windows 使用 MSVC 目标的 Clang，CLI 使用宽字符路径和 Windows CRT 的二进制 stdin。

```powershell
clang++ -std=c++20 -O2 robot_voice.cpp -o robot_voice
.\robot_voice.exe --selftest
.\robot_voice.exe --text "Hello world." -o hello.wav
Set-Content -Encoding utf8 -NoNewline input.txt "妈麻马骂。你好，Lingban！"
.\robot_voice.exe --text-file input.txt -o mixed.wav --speed 1.1 --rate 44100
```

Linux 或 macOS 用 `./robot_voice`，也可以 `printf '你好，Lingban！' | ./robot_voice -o mixed.wav`。

- 文件或 stdin 最多 10,000 个 Unicode 码点。可带一个 UTF-8 BOM。空白输入固定产生 100 ms 静音。`--text` 仅接收 ASCII。
- 默认 44,100 Hz、1 倍速。支持 16,000 到 96,000 Hz 整数和 0.5 到 2 倍速。语速同时改变停顿，连续标点分别计时。
- 合法但未覆盖的字符或无元音的词产生稳定兜底音，stderr 输出告警。非法输入和 I/O 错误以非零状态结束。指定的现有 WAV 会被覆盖，输入文件不能同时用作输出。
- [frontend.hpp](frontend.hpp) 的 `voice::analyze` 返回音节、停顿和诊断。[voice.hpp](voice.hpp) 的 `schedule` 计算绝对采样边界，`render` 将短期有效的 PCM 块同步交付给回调，`write_wav` 写文件。调用者可以使用手工构造的 `Unit` 直接测试 DSP。

## 验证和试听

在仓库根目录构建独立子项目，不需要构建 WinHTTP 客户端。以下以 Ninja 为例。

```text
cmake -S src/robot_voice -B out/voice/test -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_BUILD_TYPE=Release
cmake --build out/voice/test
ctest --test-dir out/voice/test -V
```

核心和自检始终可用。找到 Python 3 解释器时，还会执行 CLI 测试和试听样本比对。可在配置时通过 `-DPython3_EXECUTABLE=...` 指定解释器。Python 仅用于开发工具。测试目录中的 `listen/index.html` 是嵌入音频的单文件离线盲听页。

- **M0**　[手工标注](tests/m0.cpp)绕过语言前端，每组 31 个样本。A 为宽音域对照组。B 收窄音域，英文重音 +3、弱读 −2 半音，让最低重读音高仍高于最高弱读音高。C 在 B 基础上将塞音和擦音起音改为 40 和 60 ms。B 暂作默认值，听辨结果未定。
- **M6**　[样本清单](tests/listen.py)用 29 个输入重新走 CLI，逐字节比对手工 B 组。两条纯元音档位对照仅用于 M0。
- **人工记录**　先保持播放音量一致。每组随机排列四声 20 题、重音 10 题和语种 10 题。完成后可导出 JSON，包含逐题结果和听感备注。参考目标分别为 16、8、8 题正确。记录耳机或扬声器、听感和异常位置。尚未进行人工评分，暂不判定 M0 或 M6 听感通过。

### 2026-12-14 自动验证记录

同一台 Intel Core Ultra 9 275HX，Release 默认参数。计时包含启动进程、stdin 输入、合成和关闭 WAV，混排样本 26.8 秒，取三次中位数。

| 环境 | CTest | 耗时 | 占音频时长 |
|---|---|---:|---:|
| Windows x64，Clang 23.1.1 | 4/4 | 28.3 ms | 0.11% |
| WSL Linux x86_64，Clang 23.1.8 | 4/4 | 9.9 ms | 0.04% |
| macOS | 待验证 | — | — |

Linux 另以 AddressSanitizer 和 UndefinedBehaviorSanitizer 运行核心测试通过。自动覆盖词表完整性、编码和参数边界、长文本、四声、重音、停顿、增益、分块复现、RIFF 长度和文件错误。跨平台比较时长与基频轮廓，同一构建的复现检查要求字节一致。

“妈麻马骂”共 31,752 个采样点。根据 WAV 韵母早、中、晚三段的同向过零间距估算 MIDI，两端测量结果一致。

| 音节 | 早 | 中 | 晚 |
|---|---:|---:|---:|
| 妈 | 65.99 | 66.01 | 66.01 |
| 麻 | 62.47 | 63.59 | 65.16 |
| 马 | 59.39 | 58.23 | 61.86 |
| 骂 | 64.96 | 62.81 | 59.63 |

## 数据来源

- 中文取自 [Unicode 17.0.0 Unihan.zip](https://www.unicode.org/Public/17.0.0/ucd/Unihan.zip) 中的 `Unihan_Readings.txt`，使用 [kMandarin](https://www.unicode.org/reports/tr38/#kMandarin) 首选读音。保留 GB 2312 一级字，按码点排序，将组合声调符号改为 1–5，ü 写作 v，另对“吗呢了的吧们着么”选用口语轻声。多音字固定读音，不处理上下文变调。
- [生成脚本](data/generate.py) 固定上游 SHA-256。仅更新数据时在模块目录执行 `python data/generate.py /path/to/Unihan.zip`。正常编译直接使用 [pinyin.inc](data/pinyin.inc)。分发数据或内嵌数据的程序时随附 [Unicode License v3](data/UNICODE-LICENSE.txt)，原文见 [Unicode 官方许可](https://www.unicode.org/license.txt)。
- [英文例外表](data/english.inc) 为 2026-12-14 项目自编近似标注，使用 WSL Claude Code 起草，按本模块规则筛选、修正并校验，未引入外部英文发音词典。每个空格分隔的音节用 0、1、2 表示低、中、高元音，前后的 c 表示有辅音簇，星号表示主重音。核心测试检查 100 个唯一键、标注格式、重音数量和代表词。其他单词由 [拼写规则](english.hpp) 近似推断，可能发生音节或重音误判。
