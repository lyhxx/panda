# Panda 音色包制作指南

> 使用前请确认：你已取得被转换声音或参考录音中本人的适当同意。我们强烈反对任何恶意使用，包括冒充、欺诈或制作误导性音频。使用者须自行确保其使用场景符合伦理与法律要求。详见[负责任使用说明](RESPONSIBLE_USE.md)。

这份指南写给想给熊猫变声器制作或修改本地音色包的人。客户端只负责读取已经做好的音色包，不训练模型；公开包也只内置测试音色「小晴」一个包。以下规则以当前源码里的清单校验（`core/src/modelstore/manifest.cpp`）和客户端实际读取的文件为准。

只想安装和使用？看 [README](../README.md)。

## 1. 先分清：通用音色和微调音色

`manifest.json` 的 `kind` 决定包的类别。这份指南统一叫：

- **通用音色（zero-shot，零样本，`kind: "zero-shot"`）**：从一段参考录音提取 256 维说话人嵌入（`assets/spk_emb.npy`），套在基础 MeanVC2 模型上使用。不需要为这个音色重新训练模型。内置的「小晴」就是这一类。它做得快，但只是用一段声纹来条件化基础模型，不等于专门训练的发音人。
- **微调音色（fine-tuned，`kind: "fine-tuned"`）**：在通用音色的基础上再加载一份微调过的 DiT 权重 `assets/dit.safetensors`，同时仍需要 `assets/spk_emb.npy`。当前客户端能按严格格式读取它，但仓库不提供训练流程，也没有公开的真实微调权重；可以把它当作高级、预留的格式支持。

客户端做三件事：扫描 `voices/<id>/manifest.json` → 校验文件清单 → 由宿主读取 `assets/spk_emb.npy` 和（若有）`assets/dit.safetensors`。其它文件不会让模型“学会”新声音。

## 2. 一个包长什么样

以公开包内置的测试音色小晴（`voices/testfemale/`）为例：

```text
voices/testfemale/
├─ manifest.json
├─ assets/
│  ├─ icon.png
│  ├─ register.json
│  └─ spk_emb.npy
├─ reference/
│  └─ reference.wav
├─ mvc2_testfemale_rt.yaml
└─ LICENSES.json
```

共 7 个文件：`manifest.json` 本身不列进 `manifest.files`，其余 6 个文件都在清单里。目录名建议使用 `manifest.id`（小写 ASCII）。**元数据文件是包根的 `manifest.json`，没有 `pack.json`，也没有 `displayName` 字段。**

## 3. `manifest.json` 的字段

| 字段 | 必填 | 说明 |
| --- | --- | --- |
| `schema_version` | 是 | 整数，当前必须是 `1`。 |
| `format` | 是 | 固定为 `panda.voice-pack`。 |
| `id` | 是 | 稳定的内部 id：小写 ASCII 字母、数字、连字符，最长 64 个字符，首尾不能是连字符。升级时不要改它。 |
| `name` | 是 | **显示名**，也就是卡片和搜索里看到的名字（内置包是 `小晴`）。改名就改这里。 |
| `version` | 是 | 音色包版本，当前示例为 `2.0.0`。不是程序版本。 |
| `engine` | 是 | 当前只支持 `meanvc2`。 |
| `kind` | 是 | `zero-shot`（通用音色）或 `fine-tuned`（微调音色）。 |
| `entry` | 是 | 入口 YAML 的相对路径（如 `mvc2_testfemale_rt.yaml`）。它必须出现在 `files` 里。 |
| `assets_dir` | 是 | 资源目录的相对路径，通常是 `assets`。 |
| `icon` | 否 | 头像图片的相对路径，当前约定 `assets/icon.png`。文件存在时**必须**列进 `files`。 |
| `created_at` | 否 | 创建时间，ISO 8601 字符串，例如 `2026-12-19T06:00:55Z`。 |
| `files` | 是 | 数组；每项为 `{ "path", "size", "sha256" }`，规则见下一节。 |

未列出的字段会被忽略，不会生效。不要写 `pack.json`、`displayName` 这类不存在的名字。

## 4. `files` 与校验规则

这是最容易出错的地方：

1. `manifest.files` 里的路径集合，必须和包内除 `manifest.json` 以外的**全部普通文件**完全相等。少列一个、多列一个，整个包都会被跳过。
2. `manifest.json` 自己不能出现在 `files` 里。
3. `entry` 指向的 YAML 必须在 `files` 里；`manifest.icon` 指向的文件如果存在，也必须在 `files` 里。
4. 每个条目的 `size` 必须等于文件的实际字节数；`sha256` 必须是 64 位十六进制字符串（请用小写）。
5. 同一个路径不能出现两次。路径使用 `/` 分隔、相对包根；不能是绝对路径，不能包含 `..`，也不能是 Windows 保留名。
6. 改过任何一个文件（包括换了名字、头像或授权说明）后，都要重新计算它的 `size` 与 `sha256` 并更新 `files`。
7. 不要留下 `Thumbs.db`、`desktop.ini`、`.DS_Store`、`._*`、备份文件、解压临时文件之类的杂物。

缺项时通常会看到 `manifest file list does not match archive contents`、`file size mismatch`、`SHA-256 mismatch` 或 `manifest file is missing` 之类提示。

## 5. 包里的各类文件

### `assets/spk_emb.npy`

标准 NumPy `.npy`，float32 小端，shape 为 `(256,)` 或 `(1,256)`，数值有限、非零（通常已归一化）。这是宿主的说话人条件；缺文件、形状不对或读不出来时，宿主无法使用这个包。

制作方式见第 6 节。注意：这个文件只是从参考录音算出的声纹向量，不是模型训练产物。

### `assets/register.json`

通用音色的必需文件（校验器会检查它是否存在）。它记录 `id`、`name`、`engine`、`kind`、`feature_type: "spk_emb"`、`feature_file: "spk_emb.npy"`、`references`（参考音频的路径、sha256、声道数、位深、采样率、帧数、时长）和 `notes`。改 `manifest.name` 时，请同步改这里的 `name`，重新算 hash 并更新 `manifest.files`。

### `reference/reference.wav`

制作声纹用的参考录音，建议同时保留在这里，放进 `register.references` 和 `manifest.files`。当前推荐 16 kHz、单声道、PCM16；内置小晴的参考音频是 3.23475 秒、51,756 帧、103,556 字节。

客户端卡片上的「试听」会优先播放 `reference/reference.wav`；没有它时会找 `reference/` 里的第一个 `.wav`。参考音频不是推理输入——变声时用的是你当前的麦克风。注意：校验器在 `zero-shot` 时只硬性要求 `assets/spk_emb.npy` 和 `assets/register.json`，但没有参考 WAV 就没有试听。

### `LICENSES.json`

项目约定的来源说明，不是校验器强制声明的文件，但内置包和其它正式制作的包都会包含它并列入 `files`。示例字段：`voice_resources`（声音来源与授权说明）、`upstream`（上游组件及许可）、`artwork`（头像来源）。它只是包内的来源记录，不能代替授权文件或合同。

### `mvc2_<id>_rt.yaml`（`entry`）

入口 YAML 必须存在、在 `files` 中，并被 `manifest.entry` 指向。当前原生宿主不会解析这个 YAML 里的模型路径：实际推理读取的是 `assets/spk_emb.npy`、`assets/dit.safetensors` 和主程序自己的模型目录。保留它是为了符合既有包格式和清单校验。参考内置包的格式，`name` 用 `mvc2_<id>_rt`，并把 `kind` 与清单保持一致即可。

### `assets/icon.png`（头像）

可选，但强烈建议。在清单里写 `"icon": "assets/icon.png"`，并把这个文件列入 `files`。当前内置包的做法：512×512、RGBA PNG、四角透明、中心不透明，在卡片的圆形头像位里显示。程序本身只要求 `icon` 指向的文件存在且在 `files` 中；没有可用图标时会退回显示名字的首字。头像应是原创或你有权使用的作品；把来源写进 `LICENSES.json` 的 `artwork`。

### `assets/dit.safetensors`（仅微调音色）

`kind: "fine-tuned"` 的包必须有这个文件，并且仍然要有 `assets/spk_emb.npy`（校验器不会替你检查后者，但宿主需要它）。它是严格匹配 MeanVC2 120 ms DiT 的完整权重：103 个张量键、名称和 shape 与基础模型一致，只接受 F32/F16/BF16；缺键、多键、shape 不符或非浮点类型都会被拒绝，不会部分加载。加载成功时替换 DiT 并重算音色条件；失败时保留上一个音色。

没有现成的训练流程或真实微调权重随项目提供；请把这种包当作实验性格式，不要用基础模型原样覆盖来冒充“微调成果”。

## 6. 做一个通用音色：步骤

1. **先拿同意、留记录。** 参见[负责任使用说明](RESPONSIBLE_USE.md)。录音里的人要了解用途并同意；把授权范围、时间和来源记下来。
2. **准备参考录音。** 保存成 16 kHz、单声道、PCM16 WAV：单人、少噪声、无音乐或混响，尽量是正常说话的片段。长度没有统一门槛；内置包用了约 3.2 秒，未做时长与效果的系统对比，不能保证任何长度都能得到相似的声音。
3. **提取 256 维说话人嵌入。** 开发期用上游 MeanVC2 的 `preprocess/extract_spk_emb.py`（WavLM-Large + ECAPA-TDNN）。它需要单独准备 Python、PyTorch、torchaudio 和上游权重，**这些都不在客户端和任何公开 ZIP 里**，请按上游仓库安装并自行核对其许可证。一个最小用法形如：

   ```text
   python preprocess/extract_spk_emb.py --input_dir <wav-dir> --output_dir <emb-dir> --device cpu
   ```

   把生成的 `.npy` 放到 `assets/spk_emb.npy`。客户端不会训练或重新提取声纹。
4. **组装文件。** 创建 `assets/icon.png`、`assets/register.json`、`reference/reference.wav`、`mvc2_<id>_rt.yaml`、`LICENSES.json`、`assets/spk_emb.npy`。显示名写在 `manifest.name`（以及 `register.name`）。
5. **写 `manifest.json` 并生成 `files`。** 完整示例见第 12 节。可以在包的根目录（`voices/<id>/`）运行下面这段只依赖 Python 标准库的脚本，它会按包内容重写 `files`（不会改其它顶层字段；先删掉杂物）：

   ```python
   import hashlib, json
   from pathlib import Path

   root = Path(r"voices/<id>")
   manifest = json.loads((root / "manifest.json").read_text(encoding="utf-8"))
   files = []
   for path in sorted(root.rglob("*")):
       if path.is_file() and path.name != "manifest.json":
           rel = path.relative_to(root).as_posix()
           files.append({
               "path": rel,
               "size": path.stat().st_size,
               "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
           })
   manifest["files"] = files
   (root / "manifest.json").write_text(
       json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
   )
   ```

   `entry` 指向的 YAML 必须真的存在，否则校验仍会失败。
6. **放进客户端测试。** 把包目录放到 `Panda-2.0.0/voices/<id>/` 后重新启动，或把包文件夹压成 ZIP 后用「安装音色包」安装。检查卡片显示了正确的名字与头像，点「试听」能播放参考音频，再选它并「开启变声」试一次。

旧仓库里的 `python/src/panda_pack` CLI 只作历史参考，不在公开包里，也不是这份指南的必经步骤；如果使用它的 `--icon`，它会把图标处理成 256×256 的圆形 PNG，和当前小晴的 512×512 约定不一致。建议按本文手动组装，或者自己写小脚本。

## 7. 微调音色：只讲格式约定

- `manifest.kind` 写 `fine-tuned`；`assets/dit.safetensors` 必须在 `files` 中；`assets/spk_emb.npy` 仍然必需。
- 权重是 MeanVC2 120 ms DiT 的完整 state dict：103 个张量键与基础模型同名同 shape，只支持 F32/F16/BF16；不完整或含未知键都会报错。
- 宿主在切换时先加载到独立模块，成功后才替换；失败时保留旧音色。选择/切换的 `voice_pack` 路径会优先使用该包里的 `assets/dit.safetensors`。
- 本项目不提供训练脚本、不附真实微调权重，也没有公开的微调效果基准。不要把“能读取”理解成“已提供微调方案”。

## 8. 显示名（别名）与头像

- 显示名只有一个来源：**`manifest.name`**。没有 `displayName`。把 `小晴` 展示成别的名字，或者给你的包起名，都改这里。
- `manifest.id`、目录名、`mvc2_<id>_rt.yaml` 的内部 `name` 属于稳定标识。改名只改显示名，不要改 id；否则会被当成另一个包，原有的选择和覆盖关系也会丢。
- 修改 `manifest.name` 时，建议同时更新 `assets/register.json` 的 `name`，重新计算 `register.json` 的 sha256 并写回 `manifest.files`。`LICENSES.json` 的 `artwork.title` 也可以同步。
- 换头像：改 `assets/icon.png`，确认 `manifest.icon` 指向它、它列在 `files` 里，并重算它的 size/sha256。把头像来源写入 `LICENSES.json.artwork`（`path`、`title`、`source`、`license`）。
- 头像的约定是原创插画、512×512 RGBA PNG、四角透明；不要放真人照片、明星图或没授权的素材，也不要在包内塞入其它未列出的图片文件。

## 9. 安装、覆盖和删除

- **用界面安装**：在「音色库」点「安装音色包」，可以一次选一个或多个 `.zip`。安装过程中会显示进度，可以取消；同 `id` 的包已存在时会先问是否覆盖。安装后的目录在 `Panda-2.0.0/voices/<manifest.id>/`。
- **ZIP 的形状**：只接受两种——`manifest.json` 直接在 ZIP 根；或者 ZIP 根只有一个文件夹，`manifest.json` 就在这个文件夹里。多层嵌套、根下多个顶层项，都会被拒绝；它不会到处递归找包。系统自带的 `Thumbs.db`、`desktop.ini`、`.DS_Store` 之类会被安装器当作噪声忽略。
- **手动安装**：把整个包文件夹放到 `Panda-2.0.0/voices/<id>/`，确认 `<id>/manifest.json` 存在（不要再套一层），然后重新启动程序。
- **删除**：在卡片上点删除并确认。正在变声时界面会提醒先停止；正在安装时也不能删除。删除不可撤销，先确认你留着原件。
- 覆盖安装会使用新包的内容；如果只想给新包起一个新 id，记得把文件夹名也改掉。

## 10. 同意、权利与分发

- 参考录音、头像和包里的其它内容都要有合法来源与授权。先读[负责任使用说明](RESPONSIBLE_USE.md)；`LICENSES.json` 只是如实记录，不制造授权。
- 公开包只内置测试音色小晴。其它本地音色包只在本地私有打包和使用，**不要**提交到仓库，不要放进 `dist/`、公开下载或公开校验和文件，也不要在公开文档里列出名字、id 或下载地址。
- 如果要私下把包发给别人，先确认你拥有相应权利，并让对方知道使用边界。收到权利人的停止使用或删除要求时，应停止分发。

## 11. 常见校验错误

| 提示或现象 | 原因 | 处理 |
| --- | --- | --- |
| `manifest file list does not match archive contents` | `files` 与实际文件集合不一致（多了/少了） | 对照第 4 节重新生成 `files`，删掉杂物 |
| `file size mismatch: <路径>` | `size` 不是当前字节数 | 用当前文件重算 |
| `SHA-256 mismatch: <路径>` | 文件改过但 hash 未更新 | 重算 `sha256` |
| `manifest file is missing: <路径>` | 清单列了不存在的文件 | 补回文件或从清单删掉 |
| `entry is not present in the manifest file list` | YAML 没列进 `files` | 把它加入 `files` 并算好 size/hash |
| `invalid manifest id` | id 有大写、下划线或首尾连字符 | 只用小写字母/数字/连字符，长度不超过 64 |
| `unsupported schema_version` / `invalid pack format` / `unsupported engine` | 版本、格式或引擎值不对 | 分别写 1、`panda.voice-pack`、`meanvc2` |
| `zero-shot speaker embedding` / `zero-shot registration` 相关错误 | 缺 `assets/spk_emb.npy` 或 `assets/register.json` | 补齐，并确认 `assets_dir` 写对 |
| `fine-tuned DiT` 相关错误 | 微调包缺权重或张量不匹配 | 核对第 7 节的完整权重约定；同时放 `spk_emb.npy` |
| `manifest.json is not at the archive root...` | ZIP 多套了几层，或根下有多个顶层项 | 改成「根就是包」或「根下唯一文件夹是包」 |
| 卡片没有名字/头像，或音色库看不到包 | manifest 读不出来、icon 路径不对、包被校验拒绝 | 看界面提示；检查 `manifest.json` 和 `manifest.icon` |

## 12. 最小 `manifest.json` 示例

下面的 `size` 和 `sha256` 都是占位，**不能通过校验**；请用第 6 节的脚本按你的实际文件生成。

```json
{
  "schema_version": 1,
  "format": "panda.voice-pack",
  "id": "example-voice",
  "name": "示例音色",
  "version": "2.0.0",
  "engine": "meanvc2",
  "kind": "zero-shot",
  "entry": "mvc2_example-voice_rt.yaml",
  "assets_dir": "assets",
  "icon": "assets/icon.png",
  "created_at": "2026-12-19T00:00:00Z",
  "files": [
    { "path": "assets/icon.png", "size": 0, "sha256": "<64 位十六进制>" },
    { "path": "assets/register.json", "size": 0, "sha256": "<64 位十六进制>" },
    { "path": "assets/spk_emb.npy", "size": 0, "sha256": "<64 位十六进制>" },
    { "path": "mvc2_example-voice_rt.yaml", "size": 0, "sha256": "<64 位十六进制>" },
    { "path": "reference/reference.wav", "size": 0, "sha256": "<64 位十六进制>" },
    { "path": "LICENSES.json", "size": 0, "sha256": "<64 位十六进制>" }
  ]
}
```

一个 `entry` YAML 的最小结构（与内置包一致）：

```yaml
schema_version: 1
name: mvc2_example-voice_rt
engine: meanvc2
kind: zero-shot

mvc2:
  enabled: true
  encoder: common/mvc2/asr_160ms.onnx
  dit: common/mvc2/dit_base_vanilla.onnx
  vocoder: common/mvc2/vocos.onnx
  pitch: common/mvc2/fcpe.onnx
  assets_dir: assets
  coeff_dir: common/meanvc
  dit_vanilla: true
  vocoder_type: vocos
  mode: speech
  nfe: 3
```

同样，这些 `common/...` 路径是旧格式的字段，当前原生客户端不从 YAML 加载它们；保留结构只是为了让包仍被识别为合法 entry。
