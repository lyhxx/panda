<h1 align="center">熊猫变声器 (Panda Voice Changer)</h1>

<p align="center">
  <a href="CHANGELOG.md"><img src="https://img.shields.io/badge/version-2.0.0-4D6BFE?style=flat-square" alt="版本 2.0.0"></a>
  <a href="#四系统要求"><img src="https://img.shields.io/badge/platform-Windows%2010%2F11%20x64-0078D6?style=flat-square" alt="平台 Windows 10/11 x64"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-Apache--2.0-3DA639?style=flat-square" alt="许可证 Apache-2.0"></a>
  <a href="docs/DEVELOPMENT.md"><img src="https://img.shields.io/badge/C%2B%2B20-Qt%206-00599C?style=flat-square" alt="技术栈 C++20 Qt 6"></a>
  <a href="https://github.com/deepseek-ai/deepseek-harness"><img src="https://img.shields.io/badge/powered_by-dsh-4D6BFE?style=flat-square&logo=deepseek&logoColor=white" alt="powered by dsh" width="121" height="20"></a>
</p>

> 使用前请确认：你已取得被转换声音或参考录音中本人的适当同意。我们强烈反对任何恶意使用，包括冒充、欺诈或制作误导性音频。使用者须自行确保其使用场景符合伦理与法律要求。详见[负责任使用说明](docs/RESPONSIBLE_USE.md)。

**熊猫变声器** 是一款 Windows 桌面实时变声软件：把麦克风里的声音换成你选择的音色，再送到耳机、扬声器或其它软件。

当前版本：**v2.0.0**（详见[更新日志](CHANGELOG.md)）。原生桌面应用，推理与音频处理都在本机完成；解压即用，不需要安装 Python、Qt 或其它运行环境。

<p align="center">
  <img src="docs/images/main_window_light.png" alt="熊猫变声器主界面：左侧音色库内置小晴，右侧为音频设置与开启变声" width="100%">
</p>

<p align="center"><sub>主界面（浅色）· 最终 2.0.0 便携包实拍；左侧仅内置「小晴」，右侧选择麦克风、输出与监听后点「开启变声」。</sub></p>

## 一、主要功能

- **实时变声**：从麦克风采集声音，经本机实时转换后送到所选输出设备；可另开监听听自己的变声效果。停止时会排空已采集的尾音。
- **音色库**：内置测试音色「小晴」，支持试听、暂停/继续、搜索、删除，以及从本地 ZIP 安装一个或多个音色包。安装有进度显示、可取消，覆盖同名音色前会确认；变声运行中禁止删除正在使用的音色。
- **音频设置**：在右侧控制台选择输入、输出和监听设备，调节麦克风音量与输出音量；输入/输出可随时刷新设备列表。
- **声音处理**：可选的本地降噪（默认关闭，强 / 标准 / 轻三档，约增加 20 ms 算法延迟），以及按音量关闭静音的静音门。
- **桌面体验**：简洁的扁平卡片界面，支持浅色、深色、跟随系统三种主题；提示与报错只在需要时出现，常用控件带悬停说明与键盘操作。Windows 11 下窗口使用系统原生圆角。

## 二、下载与安装

公开版本以三个 ZIP 提供，没有安装器 EXE：

| 文件 | 用途 |
| --- | --- |
| `Panda-2.0.0-Windows-x64-portable.zip` | 主程序：已内置测试音色「小晴」、界面、使用文档与许可 |
| `Panda-2.0.0-Windows-x64-runtime.zip` | 运行环境：界面与推理需要的运行库 |
| `Panda-2.0.0-Windows-x64-models.zip` | 本地推理模型 |

1. 把三个 ZIP 都解压到同一个目录，确认 `panda_desktop.exe`、`panda_desktop_app.exe`、`panda_host.exe` 与 `runtime`、`models`、`voices` 位于同一个 `Panda-2.0.0` 文件夹内。
2. 打开该文件夹，双击 **`panda_desktop.exe`** 即可启动；`Start-Panda.cmd` 是等价的备用入口。
3. 不需要管理员权限，建议放在当前用户可写的本机磁盘目录运行，不要在压缩软件里直接双击。
4. 核对下载可参考 `Panda-2.0.0-Windows-x64-SHA256SUMS.txt` 中的文件哈希。

**升级**：先退出程序，再把新的 `portable` 解压覆盖到原来的 `Panda-2.0.0` 文件夹；保留 `runtime`、`models` 及你自己放在 `voices` 里的音色包。如果更新日志注明运行环境或模型有变化，再替换对应 ZIP。

> 要在微信、Discord、游戏、OBS 等软件里使用变声后的声音，还需要另行安装 VB-CABLE 一类虚拟声卡；本软件不附带该驱动，界面中提供官网入口。

## 三、快速上手

1. **打开**：双击 `panda_desktop.exe`。全新配置首次启动会显示内置音色「小晴」并自动选中它。左侧音色卡片的「试听」可以播放参考声音，再点可暂停/继续。
2. **选择输入**：在右侧「音频设置 → 输入」选择你的麦克风；不确定就保持系统默认。
3. **选择输出**：
   - 只在本机耳机/扬声器里听变声：输出选你的播放设备。
   - 给微信、Discord、游戏、OBS 等其它软件使用：先安装 VB-CABLE 并重启电脑，回到这里点输入/输出旁的刷新；把本软件的**输出**设为 `CABLE Input`，再到对方软件的麦克风设置里选 `CABLE Output`。
   - 两个名字不要选反：**`CABLE Input` 是播放设备（本软件的输出）；`CABLE Output` 是录音设备（给对方软件当麦克风）。**
4. **监听（可选）**：打开「监听变声」可边调边听，监听使用系统默认输出；建议戴耳机，避免扬声器回授。
5. **声音处理（可选）**：需要时再开降噪或静音门；安静环境保持关闭即可，详见下文。
6. **开始变声**：点底部的「开启变声」。启动时会显示进度，运行中显示状态与必要指标；再点「关闭变声」结束，程序会把已采集的尾音处理完再释放设备。关闭窗口也会结束当前实时会话。

### 降噪与静音门

- **降噪**：默认关闭；打开后可选强 / 标准 / 轻。它会更耗 CPU，安静时会自动跳过推理。开启后界面会注明约增加 20 ms 延迟；电脑较慢或出现卡顿时建议关闭。
- **静音门**：不是降噪，只是当输入音量低于阈值时不出声。适合键盘、风扇声较明显的环境；如果自己说话的开头也被截掉，就关闭它或把阈值调低。

### 音色库与音色包

- 公开包只带一个测试音色「小晴」（`voices/testfemale/`）。它是即用音色包，用于体验与本地测试，不是为某个真人专门训练的模型；不保证听起来像某个真实人物。
- 点「安装音色包」可一次选择一个或多个本地音色包 ZIP；安装时显示进度，可取消，同 ID 覆盖前会询问。也可以在退出程序后，把兼容的音色包文件夹（里面直接是 `manifest.json`）放进 `Panda-2.0.0\voices\<id>\`。
- 删除音色包不可撤销；变声运行中不能删除正在使用的音色，请先停止变声。
- 公开包不提供其它音色包的下载或分发，请自行确认所用音色包的来源和授权。制作或转换音色包见[音色包制作指南](docs/VOICE_PACK_GUIDE.md)。

## 四、系统要求

| 项目 | 要求 |
| --- | --- |
| 操作系统 | Windows 10 / Windows 11，64 位（x64）。本版本在 Windows 11 x64 上验证；Windows 10 可按同一程序使用，但未做本轮实机复测。Windows 11 下为系统原生圆角，Windows 10 下为直角窗口。 |
| 处理器 | x64 CPU，本机完成 CPU 推理；不需要独立显卡或 CUDA。 |
| 存储与内存 | 三个 ZIP 解压后约 0.8 GB，建议预留 1 GB 以上空间；实时变声运行时工作集约 0.5 GB 内存。 |
| 无需额外安装 | Python、conda、Qt、Visual Studio 或单独安装 VC 运行库都不需要，运行环境随 `runtime` 提供。 |
| 可选驱动 | 要把变声送入其它软件时，需另行安装 VB-CABLE 等虚拟声卡，并按界面提示重启电脑。 |

## 五、数据与隐私

- 变声、试听与音色包读取均在本机完成；不需要账号，不上传音频，不录音，也不保存变声结果。
- 程序自身不会主动联网；点击「下载 VB-CABLE」只会用默认浏览器打开 VB-CABLE 官网。
- 设置保存在当前 Windows 用户的配置中；诊断日志位于 `%TEMP%\panda_events.log`，可从「常规设置 → 打开日志文件」查看。
- 程序没有单独的卸载器：退出后删除解压目录即可移除程序文件（用户配置与日志需手动清理）。

## 六、常见问题

**双击 `panda_desktop.exe` 没反应，或者提示缺少 runtime、models？** 请确认三个 ZIP 已解压在同一个 `Panda-2.0.0` 文件夹里并能看到 `runtime`、`models` 目录，而不是只在压缩软件中预览。缺少组件时，启动器会弹窗说明需要补解压哪个 ZIP；也可以运行 `Start-Panda.cmd` 查看提示。

**其它软件里听不到变声，或显示「未检测到虚拟声卡」？** 先确认已安装 VB-CABLE 并重启电脑，回来后点刷新。再检查：本程序的输出选了 `CABLE Input`；对方软件的麦克风选了 `CABLE Output`；已点击「开启变声」；麦克风和输出音量不是 0。

**Windows 提示未知发布者或 SmartScreen？** 当前版本没有代码签名，可能出现此类系统提示；请只使用本项目发布页提供的文件，并核对 SHA256。

**音色库里为什么只有「小晴」？** 公开包只内置这一个测试音色，其它兼容音色包可在本地安装；公开版本不提供其它音色包的下载。小晴是即用音色，不是某个真人的微调克隆。

**安装音色包失败？** ZIP 中的 `manifest.json` 必须位于根目录，或位于根目录唯一的那个文件夹里；层级更深、根目录有多个顶层项，或文件列表/大小/SHA-256 与清单不一致，都会被拒绝。错误原因会显示在安装对话框中，详细规则见[音色包制作指南](docs/VOICE_PACK_GUIDE.md)。

**声音卡顿、延迟变高或 CPU 占用高？** 先关闭降噪并减少同时运行的程序；「常规设置」里的性能与延迟选项保持默认即可，遇到明显卡顿再查阅[开发文档](docs/DEVELOPMENT.md)中的说明。蓝牙耳机与虚拟声卡的链路本身也可能带来额外延迟，不同电脑的实时余量不同。

**支持 GPU、手机、macOS 或 Linux 吗？** 当前仅支持 Windows x64 的 CPU 实时变声，不支持 GPU 加速，也没有手机版、macOS 或 Linux 版本。

**怎样升级或卸载？** 升级方法见「下载与安装」；卸载时退出程序后删除整个 `Panda-2.0.0` 文件夹即可。

## 七、文档索引

| 文档 | 内容 |
| --- | --- |
| [CHANGELOG.md](CHANGELOG.md) | 版本更新记录与升级提示 |
| [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) | 开发文档：架构、构建、测试、实时链路、排错与已知边界 |
| [docs/VOICE_PACK_GUIDE.md](docs/VOICE_PACK_GUIDE.md) | 音色包制作指南：目录、清单、图标、授权与安装校验 |
| [docs/RESPONSIBLE_USE.md](docs/RESPONSIBLE_USE.md) | 负责任使用说明（完整声明） |
| [docs/THIRD_PARTY_NOTICES.md](docs/THIRD_PARTY_NOTICES.md) | 第三方组件、版本、修改说明与许可原文索引 |
| [LICENSE](LICENSE) · [NOTICE](NOTICE) | 项目许可证与版权归属 |

## 八、致谢与许可

项目自身代码采用 [Apache License 2.0](LICENSE)，版权与归属见 [NOTICE](NOTICE)。随包使用的 Qt、PyTorch / LibTorch、ONNX Runtime、FFmpeg、DeepFilterNet3、MeanVC2、Vocos、miniaudio 等组件适用各自的许可，完整清单与原文见[第三方组件与许可说明](docs/THIRD_PARTY_NOTICES.md)；每个公开 ZIP 都自带 `LICENSE`、`NOTICE` 与 `docs/notices/`。应用 Logo 与头像为项目原创。部分通用界面图标改编自 Feather Icons（MIT，© 2013-2023 Cole Bemis）。

本 README 是产品说明；开发、构建、性能与测试细节请移步[开发文档](docs/DEVELOPMENT.md)。
