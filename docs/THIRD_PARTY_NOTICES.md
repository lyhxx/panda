# 第三方组件与许可说明（原生 Windows 客户端 2.0.0）

本文件列出 Panda 2.0.0 原生 Windows 公开发布物中**随包分发**的第三方组件、第一方/用户来源资产，以及仅用于源码开发、**不随任何公开 ZIP 分发**的组件；同时说明许可原文位置、修改情况、动态/静态链接方式与维护规则。最后更新：2026-12-19。

- 项目自身代码采用 **Apache License 2.0**（全文见仓库根 `LICENSE`，版权与归属声明见 `NOTICE`）。第三方组件始终适用各自许可证，不因随包而改为 Apache-2.0；本文件不是正式法律意见。
- 许可原文在源码仓库的 `third_party/notices/`；打包脚本会把 `LICENSE`、`NOTICE` 复制到每一个公开 ZIP 的根目录，并把 `third_party/notices/` 下全部文件复制到每个 ZIP 的 `docs/notices/`。因此单独下载 portable、runtime 或 models 任一压缩包，包内都带齐本文件所需的许可原文与声明。文件来源与 SHA-256 见 `third_party/notices/UPSTREAM-SOURCES.md`。

## 1. 公开发布形态

2.0.0 公开物只有三个普通便携 ZIP 与一个仅列三项的 `SHA256SUMS.txt`：

| 公开 ZIP | 解压内容 | 本包内许可材料 |
| --- | --- | --- |
| `Panda-2.0.0-Windows-x64-portable.zip` | 轻量主程序（Win32 引导器、Qt GUI、原生宿主）、app-local `onnxruntime.dll`、启动脚本、README/CHANGELOG/LICENSE/NOTICE、`docs\`（含 `notices\`、`THIRD_PARTY_NOTICES.md`、`DEVELOPMENT.md`、公开文档与截图）、**唯一内置测试音色 `voices\testfemale\`（小晴）** | 根 `LICENSE`、`NOTICE`、`docs\notices\` |
| `Panda-2.0.0-Windows-x64-runtime.zip` | `runtime\qt\bin`（Qt6 DLL、QML、插件、FFmpeg、Mesa、D3DCompiler）、`runtime\torch`（LibTorch 9 个 DLL）、`runtime\ort\onnxruntime.dll`、`runtime\crt`（MSVC CRT 10 个 DLL）及说明 | 根 `LICENSE`、`NOTICE`、`docs\notices\` |
| `Panda-2.0.0-Windows-x64-models.zip` | `models\preprocess\ckpts\fastu2pp_160ms.pt`、`models\ckpts\pretrained_models\meanvc2_120ms_40ms_dit.pt`、`models\ckpts\vocos\vocos.pt`、`models\ckpts\fbank80.pt`、`models\denoise\` 下 5 个 DeepFilterNet3 文件、`models\models.sha256` 与说明 | 根 `LICENSE`、`NOTICE`、`docs\notices\` |

- 2.0.0 **不发布** voices ZIP、安装器 EXE 或单体全包。其余本地制作/私有的音色包与开发权重不进入公开 `dist\`、公开校验和或公开文档；若在 `dist\` 发现旧版 voices ZIP，由打包流程移出并归档，不随 Release 上传。用户自行放入兼容的本地音色包时，其权利与合规由使用者自行负责。
- 除公开 ZIP 外，本仓库还保留旧 Python 参考实现与开发脚本；它们不进入任何公开包，也**不在本文件第 2 节“随包第三方组件”内**（见第 4 节）。

## 2. 随包分发的第三方组件

### 2.1 portable 主包（可执行文件与宿主内嵌/根目录）

| 组件 | 版本 / 权利人 / 来源 | 许可 | 包内位置、链接与修改 | 用途 | 原文 / 声明 |
| --- | --- | --- | --- | --- | --- |
| ONNX Runtime | 1.22.0；Microsoft；Windows x64 CPU C++ SDK | MIT | `onnxruntime.dll` 放在 portable 根（与宿主 exe 同目录，保证优先于系统旧版）；runtime ZIP 的 `runtime\ort\onnxruntime.dll` 另有一份。动态加载，未修改 | 可选 DeepFilterNet3 降噪的 ONNX 推理（默认关闭） | `onnxruntime-MIT.txt`、`onnxruntime-ThirdPartyNotices.txt` |
| miniaudio | v0.11.26（2026-10-31）；David Reid | MIT-0（上游亦提供 Public Domain，本项目按 MIT-0 附文） | 头文件 `native/third_party/miniaudio.h` 编译进 `panda_host.exe`（静态嵌入），与上游下载字节一致（未修改） | WASAPI 音频设备枚举、采集、播放与监听 | `miniaudio-MIT-0.txt` |
| nlohmann/json | 3.12.0；© 2013-2025 Niels Lohmann | MIT | 源码头文件 `third_party/nlohmann/nlohmann/json.hpp` 编译进原生可执行文件（静态嵌入），未修改 | 宿主/核心的 JSON 进度、指标与控制协议 | `nlohmann-json-MIT.txt` |
| Feather Icons | © 2013-2023 Cole Bemis；https://github.com/feathericons/feather | MIT | `desktop/qml/components/Icon.qml` 第 22–49 行的多数通用界面图标路径取自 Feather Icons 或由其几何改编（如 waveform←activity、sliders、gear←settings、mic、headphones、volume←volume-2、route←repeat 等）；play、stop、pause、star 等为项目自定义或重绘。修改说明：路径被重写为 `ShapePath` 的 `PathSvg` 字符串，通过颜色/线宽参数着色，不随附 Feather 的 SVG 文件；随桌面程序编译分发 | 界面矢量图标 | `feather-icons-MIT.txt` |

- 本项目自身源码/可执行文件为 Apache-2.0（见 `LICENSE`、`NOTICE`）；第一方与用户来源资产见第 1、3 节。

### 2.2 runtime ZIP（runtime\qt\bin、runtime\torch、runtime\ort、runtime\crt）

| 组件 | 版本 / 权利人 / 来源 | 许可 | 包内位置、链接与修改 | 用途 | 原文 / 声明 |
| --- | --- | --- | --- | --- | --- |
| Qt 6.8.3 | The Qt Company Ltd. and contributors；官方 msvc2022_64 二进制（未修改） | LGPL-3.0-only（本项目选用的选项；Qt 另提供 GPL-2.0-only / GPL-3.0-only / 商业许可选项） | `runtime\qt\bin\`：33 个 `Qt6*.dll`（Core、Gui、Network、Qml、QmlMeta、QmlModels、QmlWorkerScript、OpenGL、Quick、QuickControls2 各风格、QuickDialogs2 系列、QuickEffects、QuickLayouts、QuickShapes、QuickTemplates2、Svg、Multimedia 等）、23 个插件 DLL（platforms、imageformats、iconengines、multimedia、networkinformation、tls、generic、qmltooling）与 `qml\` 子树 1,290 个 QML/插件文件。**动态链接、独立文件、可由用户替换** | 桌面界面、QML、窗口/图形/图像插件与多媒体框架 | `qt-LGPL-3.0.txt`、`qt-GPL-3.0-only.txt`、`qt-6.8.3-third-party-notices.txt`、`qt-6.8.3-LICENSE-*.txt`（42 个官方许可文本） |
| FFmpeg 7.1 | © 2000-2024 FFmpeg developers / FFmpeg Project；随 Qt 6.8.3 官方 Windows 包部署 | LGPL-2.1-or-later | `runtime\qt\bin\`：`avcodec-61.dll`（61.19.100）、`avformat-61.dll`、`avutil-59.dll`、`swresample-5.dll`、`swscale-8.dll`。动态库、未修改、可替换；二进制内配置不含 `--enable-gpl` / `--enable-version3` / `--enable-nonfree`，且含 `libavcodec license: LGPL version 2.1 or later` | Qt Multimedia 的音频解码/播放后端 | `ffmpeg-LICENSE.md`、`ffmpeg-COPYING.LGPLv2.1.txt`、`ffmpeg-NOTICE.txt` |
| Mesa 3D llvmpipe | Mesa 3D 图形库的软件光栅器；Qt 6.8.3 官方 Windows 包中的 `opengl32sw.dll`（文件字符串含 Mesa 11.2.2 / llvmpipe） | MIT 及 Boost Software License 1.0 等（按 Qt 官方归属页） | `runtime\qt\bin\opengl32sw.dll`；动态加载的软件 OpenGL 后备渲染器，未修改 | 无硬件 OpenGL 驱动时的渲染后备 | `mesa-llvmpipe-NOTICE.txt`（Qt 6.8 官方 “Mesa llvmpipe” 归属页原文） |
| Microsoft D3DCompiler 47 | Microsoft Corporation；`D3Dcompiler_47.dll` 6.3.9600.16384 | 微软专有可再分发组件条款（**非开源**） | `runtime\qt\bin\D3Dcompiler_47.dll`；windeployqt 从 Qt 官方包部署，未修改 | Direct3D 着色器编译运行库 | `microsoft-D3Dcompiler-47-NOTICE.txt`（权利人/版本/来源/条款指引，不含微软 EULA 全文） |
| MSVC C++ Runtime（VC143 / VS 2022 14.44） | Microsoft Corporation；VS 2022 Build Tools 可再分发目录 | 微软 Visual Studio 可再分发组件条款（**非开源**） | `runtime\crt\` 下 10 个 app-local DLL：concrt140、msvcp140、msvcp140_1、msvcp140_2、msvcp140_atomic_wait、msvcp140_codecvt_ids、vccorlib140、vcruntime140、vcruntime140_1、vcruntime140_threads（14.44.x，未修改） | 原生 exe 的最低 C/C++ 运行库依赖 | `microsoft-VC143-CRT-NOTICE.txt`（清单/来源/条款指引，不含微软 EULA 全文） |
| PyTorch / LibTorch | 2.5.1+cpu；PyTorch 项目及贡献者；官方 Windows shared-with-deps 发行物（build a8d6afb…，未修改） | BSD-3-Clause（PyTorch 主许可）+ 内嵌各组件的各自许可 | `runtime\torch\` 9 个 DLL：`torch_cpu.dll`、`torch.dll`、`c10.dll`、`fbgemm.dll`、`asmjit.dll`、`libiomp5md.dll`、`libiompstubs5md.dll`、`uv.dll`、`torch_global_deps.dll`。动态加载，官方二进制未修改 | panda_host 的 CPU 模型推理（MeanVC2 导出 TorchScript 模型） | `pytorch-BSD-3-Clause.txt`（官方完整 LICENSE，含 108 个第三方段落）、`pytorch-NOTICE.txt` |
| ├ fbgemm、XNNPACK、cpuinfo、kineto、protobuf、onnx、eigen、sleef、pthreadpool、libuv 等 | 随 PyTorch/LibTorch 构建静态链入 torch_cpu 等 DLL 或随附为 uv.dll | 各自许可（BSD-3-Clause、MIT、BSD-2-Clause、Apache-2.0、Zlib 等，详见 PyTorch LICENSE 的 `Name: third_party\…` 段落） | 静态嵌入相应 PyTorch DLL；uv.dll 为独立动态 DLL | PyTorch 运行时组件 | 已含于 `pytorch-BSD-3-Clause.txt`、`pytorch-NOTICE.txt` |
| ├ asmjit | `asmjit.dll`；AsmJit 项目（© 2008-2025 Petr Kobalicek，上游 LICENSE.md） | Zlib | 独立动态 DLL，随 LibTorch 分发 | PyTorch 运行时 JIT 辅助 | `asmjit-LICENSE.txt` |
| ├ oneDNN | LibTorch 自带 `share/doc/dnnl/`；Intel oneDNN | MIT（另附第三方程序声明） | 静态链入 `torch_cpu.dll`（不单独发布 DLL） | CPU 卷积/算子加速 | `onednn-LICENSE.txt`、`onednn-THIRD-PARTY-PROGRAMS.txt` |
| ├ Intel OpenMP Runtime | `libiomp5md.dll`（文件版本 20240320，© 1997-2024 Intel Corporation）与 `libiompstubs5md.dll`；随官方 LibTorch 2.5.1+cpu 分发 | Intel 自身条款（**不在 PyTorch BSD-3 范围内**）；独立官方许可原文**尚未取得** | 独立动态 DLL，官方二进制未修改 | torch_cpu 的 OpenMP 并行运行时 | `intel-openmp-NOTICE.txt`（记录身份/来源与限制；正式商业发布前需向 Intel/PyTorch 取得官方条款，见 §6） |
| ONNX Runtime（runtime 副本） | 1.22.0；Microsoft | MIT | `runtime\ort\onnxruntime.dll`；动态、未修改 | 可选降噪推理（与 portable 根副本相同文件） | `onnxruntime-MIT.txt`、`onnxruntime-ThirdPartyNotices.txt` |

**Qt 6.8.3 内嵌第三方组件**：Qt 官方二进制内嵌/依赖第三方代码（例如 PCRE2 10.45、zlib 1.3.1、libpng 1.6.47、libjpeg-turbo 3.1.0、FreeType 2.13.3、HarfBuzz 10.4.0、Unicode 数据、double-conversion、tinycbor、libpsl、sqlite、glslang/SPIRV 等）。Qt 在官方 SBOM（`qtbase-6.8.3.spdx.json`、`qtdeclarative-6.8.3.spdx.json`、`qtmultimedia-6.8.3.spdx.json`、`qtsvg-6.8.3.spdx.json`、`qtshadertools-6.8.3.spdx.json`）中给出的归属索引，整理于 `qt-6.8.3-third-party-notices.txt`；其对应的许可原文由 Qt 6.8.3 官方各模块 `LICENSES/` 目录取得，放在 `qt-6.8.3-LICENSE-*.txt`（42 个文件）。部分归属条目对应未部署的 Qt 源码模块/工具，一并保留以保证归属完整。

### 2.3 models ZIP（models\）

| 组件 | 版本 / 权利人 / 来源 | 许可 | 包内文件、链接与修改 | 用途 | 原文 / 声明 |
| --- | --- | --- | --- | --- | --- |
| MeanVC2 | ASLP-lab；上游仓库 https://github.com/ASLP-lab/MeanVC2 ，审计 commit `13acf84c1bf135ea5edad9c245b345289b06b33e`（2026-09-13）。上游 README “License & Disclaimer” 声明 Apache-2.0；该 commit 的上游 checkout 内没有 LICENSE/NOTICE 文件 | Apache-2.0（依据上游 README 声明） | `models\preprocess\ckpts\fastu2pp_160ms.pt`（Fast-U2++ 160ms，权重文件，246,275,643 B，上游来源未改）；`models\ckpts\pretrained_models\meanvc2_120ms_40ms_dit.pt`（由上游 120ms DiT 导出的流式 TorchScript，70,903,123 B，**Panda 修改了文件格式与流式推理图**）；`models\ckpts\fbank80.pt`（Panda 由上游 fbank 配置导出为 TorchScript，8,533 B）。项目源码 `native/src/inference/meanvc2_runner.cpp` 是 Panda 对上游推理运行时子集的 C++ 移植（项目同为 Apache-2.0） | 零样本变声：编码器/DiT/fbank 特征前端 | `meanvc2-Apache-2.0.txt`（Apache-2.0 标准全文）、`meanvc2-NOTICE.txt`（来源、commit、声明引用与修改说明） |
| Vocos | © 2023 Charactr Inc.；权重来自 MeanVC2 仓库的 `ckpts/vocos/vocos.pt` | MIT | `models\ckpts\vocos\vocos.pt`（33,223,674 B）；未修改 | 声码器，将 DiT 输出重建为 16 kHz 波形 | `vocos-MIT.txt` |
| DeepFilterNet3 low-latency ONNX | © 2021 Hendrik Schröter 及贡献者；DeepFilterNet v0.5.6（https://github.com/Rikorose/DeepFilterNet）；官方 `DeepFilterNet3_ll_onnx.tar.gz`（36,359,660 B，SHA-256 `5998e58e…cf3a`） | **Apache-2.0 OR MIT** 双许可（可选其一；本项目随附两份原文） | `models\denoise\config.ini`（2,097 B，官方配置，未改）；`enc_feat.onnx`（584,353 B）、`enc_post.onnx`（6,377,609 B）、`erb_dec.onnx`（12,812,944 B）、`df_dec.onnx`（19,255,854 B）为**由 Panda 开发脚本修改的派生图**：将 6 个 GRU 初始隐状态提升为 state_in/state_out 端口，并把 encoder 拆为 enc_feat 与 enc_post；学习权重与其他算子未改，但图接口/文件名已改变（详见 `deepfilternet-NOTICE.txt`）。项目 C++20 实现 `native/src/core/denoise.cpp` 参照该算法与配置运行派生图 | 可选原生语音降噪（默认关闭） | `deepfilternet-LICENSE`（双许可声明 + MIT 全文）、`deepfilternet-LICENSE-APACHE.txt`（上游 Apache-2.0 原文）、`deepfilternet-NOTICE.txt`（修改声明） |

## 3. 第一方与用户来源资产（非第三方软件）

| 资产 | 来源与权利说明 | 随包位置 / 记录 |
| --- | --- | --- |
| 内置测试音色“小晴”（`testfemale`，即用音色／零样本） | 参考录音由**用户提供**。说话人嵌入（256 维 `spk_emb.npy`）由开发期官方 MeanVC2 的 WavLM-Large + ECAPA-TDNN 从该录音提取；WavLM/ECAPA 权重与制作脚本不随任何公开包。零样本包不是为“小晴”微调的 DiT 权重，不保证相似度 | 仅内置 `voices\testfemale\` 整包（7 个文件，282,791 B）：`manifest.json`、`assets\register.json`、`assets\spk_emb.npy`、`assets\icon.png`、`reference\reference.wav`、`mvc2_testfemale_rt.yaml`、`LICENSES.json`；来源/使用说明以随包 `LICENSES.json` 与 `manifest.json` 为准 |
| 音色头像 | 全部 6 张音色头像为项目原创：assets-artist 以手写 SVG 矢量插画在本地无头浏览器栅格化的 512×512 RGBA PNG；虚构卡通形象，不使用真人照片、明星图像、下载素材或外链字体。公开包包含「小晴」的 `assets/icon.png`（175,265 B，SHA-256 `404d9698…1be0`） | `voices\testfemale\assets\icon.png`；`LICENSES.json` 的 `artwork` 字段 |
| 应用 logo 与自定义图标 | `desktop\assets\logo.svg` / `logo.png` 为项目原创绘制的熊猫形象；界面中不属于 Feather Icons 的自定义图标亦为项目原创。旧版草稿图标不再使用、不进入发布包 | 编译进桌面程序资源；不列为第三方组件 |
| 文档截图 | 来自本项目的界面截图；公开文档只使用不含个人设备名、账号信息或私有音色包的经审核截图 | `docs\images\`（随 portable 的 `docs\images\`） |

> 声音使用提醒：变声软件不得用于冒充、欺诈、骚扰或其他违法用途。使用真实人物声音（包括参考录音、嵌入或微调权重）须取得权利人同意并遵守适用法律；本地音色包的来源合法性由制作者/使用者自行负责。该提醒不改变、不缩小 `LICENSE` 授予的权利，也不是对 Apache-2.0 的附加许可条件。

## 4. 链接方式、修改与源码/替换说明

- **动态链接且可替换的第三方库**：Qt6（`runtime\qt\bin\Qt6*.dll`、插件、QML）、FFmpeg（`runtime\qt\bin\av*-*.dll / sw*-*.dll`）、Mesa `opengl32sw.dll`、`D3Dcompiler_47.dll`、MSVC CRT（`runtime\crt\*.dll`）、LibTorch（`runtime\torch\*.dll`）、ONNX Runtime（`onnxruntime.dll` 与 `runtime\ort\onnxruntime.dll`）。这些文件由其各自上游/官方构建提供，Panda 未修改其二进制。Qt/FFmpeg 等位于独立目录或独立文件，用户可替换为接口兼容的自编译/修改版本；Panda 未设置禁止调试、逆向或替换的技术限制。
- **静态编译进可执行文件的第三方代码**：miniaudio（头文件编译进 `panda_host.exe`）、nlohmann/json（头文件编译进原生可执行文件）、PyTorch 内嵌的各类第三方库（链入相关 PyTorch DLL）、oneDNN（链入 `torch_cpu.dll`）、Feather Icons 路径（编译进桌面程序资源）等，按各自许可随附归属与原文。
- **本项目对第三方材料所做的修改**：
  1. MeanVC2：`meanvc2_120ms_40ms_dit.pt`（上游 120ms DiT 的流式 TorchScript 导出改写）、`fbank80.pt`（上游配置导出为 TorchScript）；权重来自上游，文件格式与计算图有调整。详见 `meanvc2-NOTICE.txt`。
  2. DeepFilterNet3：`enc_feat.onnx`、`enc_post.onnx`、`erb_dec.onnx`、`df_dec.onnx` 为官方 `_ll` ONNX 的派生修改版（GRU 状态端口外提、encoder 拆分；权重未改）。详见 `deepfilternet-NOTICE.txt`（Apache-2.0 §4(b) 修改声明）。
  3. Feather Icons：仅将部分通用路径转写为 QML `PathSvg` 字符串并调整笔画/填充/尺寸；少量图标为项目重绘。详见 `feather-icons-MIT.txt` 与 `Icon.qml`。
  4. 项目自身源码/可执行文件对第三方库的调用不改变第三方文件本身；除上述外，未修改 Qt/FFmpeg/Mesa/Microsoft/PyTorch/ONNX Runtime/miniaudio/nlohmann 的官方文件。
- **LGPL 说明（Qt / FFmpeg）**：
  - Qt 6.8.3 按 **LGPL-3.0-only** 选项使用。LGPLv3 通过 GPLv3 补充条款构成，故随附 `qt-LGPL-3.0.txt` **与** `qt-GPL-3.0-only.txt`；同时随附 Qt 内嵌第三方归属与许可文本。桌面程序动态链接 Qt，用户可按需替换 `runtime\qt\bin` 中的 Qt 库；如用户修改 Qt 本身，应自行遵守 LGPL 对修改版本的源码提供义务。详细开源许可文本与源码获取方式见 Qt 官网（https://www.qt.io/licensing/open-source-lgpl-obligations）；本项目未购买 Qt 商业许可，本文件不代表 Qt 对 Panda 的认可。
  - FFmpeg 7.1 以 **LGPL-2.1-or-later** 动态库随 Qt 分发（无 GPL/nonfree 构建配置），随附 FFmpeg 许可原文与署名；FFmpeg 7.1 对应源码可从 https://github.com/FFmpeg/FFmpeg/tree/n7.1 或 https://ffmpeg.org 获取；这些 DLL 来自 Qt 6.8.3 官方 Windows 二进制发行物（https://github.com/qt/qtmultimedia/tree/v6.8.3 为 Qt 侧项目页）。若未来商业发布需要更具体的源码提供或书面要约安排，请与发布负责人或法务确认。
- **微软专有组件**：`D3Dcompiler_47.dll` 与 `runtime\crt\` 下 10 个 MSVC CRT DLL 是微软可再分发组件，适用微软自身许可条款，不是开源软件，不属于项目 Apache-2.0 或任何开源许可的覆盖范围；本包未复制微软 EULA 全文，仅记录权利人、版本、文件清单、来源与条款指引（见 `microsoft-D3Dcompiler-47-NOTICE.txt`、`microsoft-VC143-CRT-NOTICE.txt`）。
- **Intel OpenMP 限制**：`libiomp5md.dll` 与 `libiompstubs5md.dll` 来自官方 LibTorch 2.5.1+cpu 分发包，PyTorch 的 BSD-3 LICENSE 未包含 Intel OpenMP 的许可条款；截至 2026-12-19 本仓库未取得可随包分发的独立官方 Intel 条款原文，`intel-openmp-NOTICE.txt` 如实记录了文件身份、版本、来源与该限制。正式商业发布前应向 Intel/PyTorch 官方渠道取得相应条款文本并更新本清单与通知文件。
- **MeanVC2 声明的证据边界**：上游仓库在审计 commit 处只有 README 的 Apache-2.0 声明而无 LICENSE 文件；本项目据此声明并随附 Apache-2.0 标准全文。建议保留上游 README/commit 记录，并在需要更强法律确定性时向上游作者或法务确认。

## 5. 仅源码/开发阶段使用，不随任何公开 ZIP 分发

以下组件/工具存在于仓库源码、开发机（被 git 忽略的 `.tools` 或仓库外依赖）或历史文档中，**不在任何公开 ZIP 内**，因此不适用第 2 节的随包原文清单：

| 类别 | 具体项 | 许可/说明 |
| --- | --- | --- |
| Python / conda / Miniforge 环境 | `environment.yml` 固定的 Python 3.11 环境及 131 个 pip 包（含 torch/torchaudio 2.5.1+cpu、onnxruntime 1.30.0 Python 版、DeepFilterNet/DeepFilterLib、librosa、soundfile、soxr、numpy、scipy、transformers、s3prl、wandb 等） | PSF-2.0 及各包自身许可。客户端不启动 Python。`python-PSF-2.0.txt` 作为历史/开发参考被一并放入 `docs\notices\`，**不表示 Python 随包分发** |
| 说话人编码器权重 | `deps\MeanVC2\preprocess\ckpts\` 下 WavLM-Large（wavlm_large.pt、wavlm_large_finetune.pth、wavlm_large_cfg.pt）等 | 仅开发期提取说话人嵌入；本审计未核验其上游再分发许可；不随包。若要单独分发须另行审计 |
| 完整 MeanVC2 上游仓库 | `deps\MeanVC2` 的源码、训练/提取脚本、原始的 meanvc2_120ms_40ms.safetensors 等 | 依据上游 README 声明 Apache-2.0；不整体进入公开包，仅导出/权重四件见 §2.3 |
| 模型导出/训练/评测/音色包制作工具 | `native/tools/`、旧 `python/src/panda_pack`、`.tools/ref`、`.tools/voice_authoring`、`.tools/voices` 测试夹具等 | 仅开发/历史对照；不随包 |
| DeepFilterNet 源码与官方归档 | `.tools/ref/dfn_onnx/` 下源码、tar.gz、oracle/bench 脚本 | 双许可 Apache-2.0/MIT；仅开发机，不随包（派生模型见 §2.3） |
| Qt/LibTorch/ONNX Runtime SDK 开发文件 | Qt 头文件/库/构建工具（moc、rcc、qmake、windeployqt、sbom）；LibTorch 的 include、*.lib、CMake 文件、protoc.exe；ORT 的 include、.lib、PDB、providers_shared 等 | 仅编译/开发机使用；随包运行文件见 §2.2 |
| 私有音色包及原始素材 | 用户提供的其余录音、开发期提取的嵌入、头像母版/生成器（`.tools/real_voices/_avatar_design`）等 | 不提交、不进入公开包；私有分发须自行确认权利 |
| 外部工具/服务 | VS Build Tools 2022、CMake、Ninja、Windows SDK、Chrome Headless（头像栅格化）、Windows System.Speech（开发测试语音合成） | 仅开发环境工具，不随包 |
| VB-CABLE | 仅界面提供 VB-Audio 官方下载链接，不附安装程序或驱动 | VB-Audio 的捐赠软件；用户自行安装并遵守其条款 |

## 6. 系统 DLL / API（Windows 提供，不随包）

- 项目直接使用 Windows 系统 API/DLL：`dwmapi`、`propsys`、`ole32`、`winmm`、`shell32`、`bcrypt`，以及 user32/gdi32/advapi32/rpcrt4/kernel32/ntdll/ws2_32 等系统组件，由 Windows 提供，不随包。
- Qt / 插件还调用系统图形、媒体与网络设施：Direct3D/DXGI、Windows Media Foundation（`windowsmediaplugin.dll`）、Windows Schannel（`qschannelbackend.dll`）、WASAPI（miniaudio 后端）等。这些系统组件不随包、不列入第三方开源清单。
- **例外**：实际被复制进公开 ZIP 的 `D3Dcompiler_47.dll`、`opengl32sw.dll` 与 10 个 MSVC CRT DLL 已在 §2.2 列出，须按其各自条款处理；UCRT（`ucrtbase.dll` 等）由 Windows 10/11 系统提供，`runtime\crt` 不包含。

## 7. 维护与发布验收规则

1. 新增、替换或移除任何随包 DLL/模型/资源/数据时，同步更新本文件（版本、权利人/来源、实际许可、包内位置、链接/修改说明、原文文件名）、`third_party/notices/` 下对应许可原文、`third_party/notices/README.md`、`third_party/notices/UPSTREAM-SOURCES.md` 以及 `scripts/package_native_windows.ps1` 的必需 notices 清单。不得只改其中一处。
2. 许可原文必须来自可信上游并保持字节/文本完整；自写文件只作事实性归属、来源、修改与限制声明，不臆造或改写许可证文本。无法取得原文的组件（目前为 Intel OpenMP）必须在随包通知中如实标注限制，并在正式商业发布前补齐或由负责人决策。
3. 打包脚本对三个归档分别校验：根 `LICENSE`/`NOTICE` 与仓库一致；`docs/notices/` 含全部源通知文件且 SHA-256 一致；必需文件缺失即失败。发布验收时仍应人工解压三个 ZIP 逐一确认（尤其确认 portable 的 `voices\` 只有 `testfemale` 与 `README.txt`，`dist\` 中无 voices ZIP 或旧私有包）。
4. 不在许可证原文或归属缺失时发布；不把仅开发使用或私有的组件写成“随包分发”；不在公开文档、校验和或截图中泄露其它私有音色包、真实人物信息或本机路径。涉及用户提供录音/人物声音时，只陈述可核实的确认内容，不编造授权书或许可范围。
5. 本文件最后更新：2026-12-19。若未来更改项目许可或分发形态（如新增 voices ZIP、安装器、静默更新等），须重新审计第三方义务后再发布。

## 8. 相关文件

- `LICENSE`、`NOTICE`：项目自身许可与版权声明。
- `third_party/notices/README.md`：通知文件与组件映射；`third_party/notices/UPSTREAM-SOURCES.md`：原文来源 URL、版本与 SHA-256。
- `docs/DEVELOPMENT.md`：构建、模型来源与打包验收细节（开发文档）。
- `docs/VOICE_PACK_GUIDE.md`：音色包制作、安装与头像/授权注意事项。
- `docs/RESPONSIBLE_USE.md`：声音使用伦理、同意与合法使用提醒（项目规范，不改变 Apache-2.0 授权范围）。
- 随包位置：每个公开 ZIP 根目录的 `LICENSE`、`NOTICE`，以及 `docs/notices/`（本文件位于 portable 包的 `docs/THIRD_PARTY_NOTICES.md`）。