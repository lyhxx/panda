# Panda 开发文档

> 使用前请确认：你已取得被转换声音或参考录音中本人的适当同意。我们强烈反对任何恶意使用，包括冒充、欺诈或制作误导性音频。使用者须自行确保其使用场景符合伦理与法律要求。详见[负责任使用说明](RESPONSIBLE_USE.md)。

本文写给要修改、构建、调试或打包 Panda 的开发者。安装和使用看 [README](../README.md)，音色包格式与制作看 [音色包制作指南](VOICE_PACK_GUIDE.md)，用户可见变化看 [更新日志](../CHANGELOG.md)。

文中“实测”如无特别说明均指 2026-12-19 在 Windows 11 x64 开发机上的结果。“本机隔离干净环境”是在同一台开发机上清空 `QT_*`、`QML_*`、`PANDA_*`、`PYTHON*`、`CONDA*`、`VC*` 等环境变量、PATH 只留系统目录的干净进程环境；不是另一台新电脑。

## 1. 项目边界

本仓库是熊猫变声器的客户端运行时与发布工程：Qt 6 桌面界面、原生推理与音频宿主、音色包清单校验与安装、Windows 打包脚本。`python/`、`cli/` 和 `tests/` 是 1.0.0 时期 Python 实现的参考与回归对照，仍用于数值和旧测试，但原生客户端的启动、推理和发布都不调用它们。

- 公开只发三个 ZIP：`portable`（主程序、启动器、内置测试音色小晴）、`runtime`（Qt/QML、LibTorch、ONNX Runtime、MSVC 运行库）、`models`（9 个明文模型与 `models.sha256`）。没有安装器 EXE，没有 voices ZIP。
- 公开包只内置 `voices/testfemale`（显示名“小晴”）。其它本地音色包只由维护者本地私有打包，不进入 `dist/`、公开校验和或文档，也不提交。
- 不包含 Python/conda 运行时、WavLM/ECAPA、40 ms 模型、训练/导出/音色包制作工具、随机测试夹具或 `.enc` 加密模型。
- 音色包格式见 [VOICE_PACK_GUIDE.md](VOICE_PACK_GUIDE.md)。客户端只读包，不训练、不生成声纹嵌入。

## 2. 架构与数据流

### 2.1 进程与线程

```text
用户双击
  │
  ▼
panda_desktop.exe            Win32 引导器（无 Qt；打包时由 panda_launcher.exe 改名）
  │ 设置包内 PATH / QT_* / PANDA_*，CreateProcessW
  ▼
panda_desktop_app.exe        Qt 6 QML/C++ 界面（开发构建里的目标名是 panda_desktop）
  │ QProcess 管道：stdin 逐行 JSON / stdout 逐行 [panda.*]
  ▼
panda_host.exe               C++20 推理与音频宿主
  ├─ AudioEngine              WASAPI：采集 / 主输出 / 监听
  ├─ RealtimeSession          输入队列 → 单推理线程 → JitterBuffer
  ├─ MeanVC2Runner            LibTorch CPU：fbank → Fast-U2++ → DiT → Vocos
  └─ Dfn3Denoiser（可选）      ONNX Runtime CPU
```

- **引导器**：`panda_desktop.exe` 只链系统 DLL、静态 MSVC CRT，不依赖 Qt/Python。它从自身目录确定根，检查 `panda_desktop_app.exe`、`panda_host.exe`、`runtime\qt\bin\Qt6Core.dll`、`models\preprocess\ckpts\fastu2pp_160ms.pt` 是否存在；缺件用 MessageBoxW 中文提示。然后设置 `PATH`、`QT_PLUGIN_PATH`、`QT_QPA_PLATFORM_PLUGIN_PATH`、`QML2_IMPORT_PATH`、`QML_IMPORT_PATH`、`PANDA_HOST`、`PANDA_MEANVC2_ROOT`、`PANDA_VOICES_ROOT`，拉起 `panda_desktop_app.exe` 并等待它退出。开发构建里 Qt GUI 目标叫 `panda_desktop.exe`，打包时改名 `panda_desktop_app.exe`，再把 `panda_launcher.exe` 改名 `panda_desktop.exe`。
- **桌面**：`desktop/` 下的 Qt 6 QML/C++ 程序。用 `QProcess` 管宿主进程；音色库扫描与安装、预览、音量、设置保存在界面侧。界面线程不做模型推理。
- **宿主**：`panda_host.exe` 负责模型加载、WASAPI、实时会话、降噪和 JSON 行协议。stdout 只发协议行，stderr 走 UTF-8 诊断。
- **线程**：主线程加载模型、warmup、建会话与重配；stdin 控制线程逐行解析 JSON；采集/输出/监听回调线程做实时音频；单独一个 worker 线程按 2560 样本（160 ms）块串行调用 `MeanVC2Runner::process_chunk`。

### 2.2 音频与模型链路

```text
麦克风 48 kHz mono f32（约 480 帧 / 10 ms 回调）
  → 输入电平 → 输入增益 → 可选 Dfn3Denoiser（48 kHz，固定 20 ms 算法延迟，安静时旁路）
  → 重采样 48k→16k → 输入噪声门 → 有界输入队列（20480 样本 / 1.28 s）
  → worker：MeanVC2Runner（2560 样本/块）
       fbank80 → Fast-U2++ 160 ms → 流式 DiT 120 ms（vc_steps=2，KV/offset 缓存）→ Vocos
  → JitterBuffer（默认预滚 1 块、上限 6 块；超过 target+4 块时 trim）
  → 输出增益 → SoftLimiter（默认 ceiling 0.891）→ 输出设备
  └──────────────── 监听 tap（独立缓冲）→ 监听增益 → 监听设备
```

- 设备侧 48 kHz，引擎侧 16 kHz。`StreamResampler` 为 63-tap 整数比多相 FIR；soft limiter、NoiseGate、JitterBuffer 都是 C++20 原生实现，测试在 `panda_native_dsp_tests`。
- `JitterBuffer` 首次预滚 `prefill_chunks × 2560` 样本，默认 1 块；`max_backlog_chunks` 默认 6，溢出丢最旧帧并计 `dropped_frames`；`buffer_ms = depth / 16`。未达到预滚前输出静音并计 `prefill_frames`（不是欠载）。
- 监听是主输出经输出增益/限幅后旁路出来的独立缓冲；`output_muted=true` 只把主输出设备清零，监听照常。`output_device -1` 表示不输出，此时必须有监听设备才能启动。
- `input_rms/peak/clipped` 始终取原始采集块（增益、降噪、门之前）；`processing_ms` 是推理 worker 的耗时，**不包含**采集回调里的 denoise 时间。`input_latency_ms`、`output_latency_ms`、`device_block_ms` 当前是占位 0.0，不是实测端到端延迟。

### 2.3 热切换、停止与 flush

- 改变 `voice_pack`、`denoise`/`denoise_level`、设备或名称、`prefill_chunks`/`max_backlog_chunks` 会触发重配：立即 `AudioEngine.stop()`（等回调退出）→ 清输入队列并等在途推理结束 → 更新 denoiser / DiT / 说话人嵌入 / 抖动缓冲 → 重置状态 → 重新启动三条流。增益、门控、输出静音这类实时值直接生效，不重开流。
- 切换 `voice_pack`：读取 `<pack>/assets/spk_emb.npy`；若新包有 `assets/dit.safetensors` 且与当前不同，先在独立模块里完整加载 DiT，成功后才替换并重算音色条件；失败则 stderr 报错并保留旧音色。成功时 stdout 输出 `[panda.voice] {"ok":true}`。
- `flush`（或 stdin EOF）：停止接收新采集 → 等在途请求处理完（上限 1 s）→ 追加 3 个空块把 ASR/Vocos 缓存里的尾音推出来 → 等输出发布（上限 2.2 s）→ 等主输出与监听缓冲排空（上限 2.2 s；无主输出时自己 drain）→ 发最后一条 metrics 与 `[panda.flush]` 后退出 0。这样停止时不会直接切断最后一段。
- 桌面在停止会话时先发 flush；超时再用 terminate/kill 兜底。
- 启动进度固定为 `[panda.progress]` 的 5 → 72 → 88 → 100，随后 `[panda.ready]`。正常退出 0；参数或运行异常通常返回 2 或非 0，诊断在 stderr。

## 3. 仓库布局

| 路径 | 内容 |
| --- | --- |
| `core/` | `include/panda/version.hpp`（唯一版本来源）、`product.hpp`；`modelstore/manifest.cpp`（清单校验）、`installer.cpp`（ZIP 安装）、`audio/realtime_stats.cpp`。 |
| `native/` | 宿主源码与测试：`include/panda/native/`、`src/inference`（runner、WAV、safetensors）、`src/audio/audio_engine.cpp`、`src/core`（dsp、jitter_buffer、denoise）、`src/host/realtime_host.cpp`、`src/main.cpp`、`tests/`；`tools/` 是导出/研究脚本，不进发布包。 |
| `desktop/` | Qt 界面：`src/`（控制器、协议、音色库模型、设置存储、主题、Windows 音量）、`qml/`（`Main.qml`、`components/AudioSettingsPanel.qml`、`pages/VoiceLibraryPage.qml`、`AppSettingsDialog.qml` 等）、`launcher/panda_launcher.cpp`、`assets/`、`tests/`。 |
| `scripts/` | `run_dev_desktop.ps1`（开发启动）、`Start-Panda.cmd`（备用入口模板）、`package_native_windows.ps1`（公开三包打包）、`package_private_voices.ps1`（本地私有包，不进 dist）。旧 `package_windows.ps1`、`install_windows.ps1` 等只作历史。 |
| `tests/`、`python/`、`cli/` | 1.0.0 的 Python 参考实现、CLI 与 197 个旧测试，legacy；不在客户端或发布包里。 |
| `third_party/` | `notices/` 许可原文（打包时复制到三个 ZIP 的 `docs/notices/`）、nlohmann/json 头文件等。 |
| `docs/` | 本文件、`VOICE_PACK_GUIDE.md`、`RESPONSIBLE_USE.md`、`THIRD_PARTY_NOTICES.md`、`images/` 最终截图。源码仓库没有 `notices/` 副本；打包时才由 `third_party/notices/` 写入公开 ZIP 的 `docs/notices/`。 |
| 忽略目录 | `build/`、`.tools/`（工具链、模型、日志、开发音色源）、`dist/`、`deps/`、`local_private_voices/`；都不提交。 |

`core/src/modelstore/manifest.cpp` 的校验规则与格式字段写在 [音色包制作指南](VOICE_PACK_GUIDE.md)，这里不重复。几个关键入口：

- `desktop/src/main.cpp`：启动、版本/产品名、DWM 窗口圆角（`DWMWA_WINDOW_CORNER_PREFERENCE=33`，仅 Windows 11 有原生圆角）。
- `desktop/src/realtime_controller.cpp`：宿主进程生命周期、参数组装、实时控制推送、参考音频试听（`QMediaPlayer`）。
- `desktop/src/pack_list_model.cpp`：扫描 `voices/`、显示名/图标/参考音频角色、ZIP 安装队列与进度。
- `desktop/launcher/panda_launcher.cpp`：打包后的 `panda_desktop.exe` 引导器。
- `native/src/main.cpp`：宿主 CLI；`native/src/host/realtime_host.cpp`：会话、控制与协议。

## 4. 开发环境

| 组件 | 验证版本 | 用途 |
| --- | --- | --- |
| Windows | Windows 11 x64（本轮实测） | 目标平台；Windows 10 未实机复测。 |
| VS Build Tools 2022 | MSVC 14.44 x64；Windows SDK 10.0.26100.0 | 构建 C++；只构建时需要。 |
| CMake | 3.31.6 | 配置、构建、CTest。 |
| Qt | 6.8.3 `msvc2022_64`：Quick、QuickControls2、QuickDialogs2、Multimedia、Test；windeployqt | 桌面界面与预览。 |
| LibTorch | 2.5.1+cpu | 推理。Windows 包的 DLL 在 `lib\`。 |
| ONNX Runtime SDK | 1.22.0，Windows x64 CPU | 编译/运行可选降噪。 |
| Python | 3.11，仅 legacy | 旧参考测试、旧 `panda_pack` CLI；客户端不需要。 |

下文用 `<repo>`、`<qt>`、`<torch>`、`<ort>`、`<meanvc2>` 代替本机路径；不要把开发机绝对路径写进脚本或文档。依赖目录、构建目录都在仓库外或被忽略。

### 4.1 模型与运行时文件

`<meanvc2>` 是模型根（宿主的 `--meanvc2-root`）。四个 MeanVC2 文件与五个 DeepFilterNet 文件必须如下：

| 相对模型根 | 字节数 | SHA-256 |
| --- | ---: | --- |
| `preprocess/ckpts/fastu2pp_160ms.pt` | 246,275,643 | `9a372c1b7178f564a15da1cd36901d7d0c9081a2fabf53cb6cc0d971deca4928` |
| `ckpts/pretrained_models/meanvc2_120ms_40ms_dit.pt` | 70,903,123 | `32cdae1df75adee55c3438d4c98c69462f1dd9ff2d9b096571d3877beb7bb9b3` |
| `ckpts/vocos/vocos.pt` | 33,223,674 | `df1f2ba9f7ac35c96832579421ee1ed913a68c3a1d2f8a6536739f902f194a93` |
| `ckpts/fbank80.pt` | 8,533 | `41afa51050f9efb51876bd24c59d7aad716ac5eddd2d59248b1916f7dbf9ea5e` |
| `denoise/config.ini` | 2,097 | `582f4ff77fc42b20e623d09937d0fec1727e1750780627d8156b17684f7595ce` |
| `denoise/enc_feat.onnx` | 584,353 | `f30318805d32eb0d8c1bf15b602a4e6d9fcd9e1325132d4ee25de5088d745e27` |
| `denoise/enc_post.onnx` | 6,377,609 | `377a5e354ff0b3ad0de9abe683afe61874a4e1094e8645bd783038590c8f79fe` |
| `denoise/erb_dec.onnx` | 12,812,944 | `f9edf96638d421cb9f990d17240db1ca6e4d1ba7b150f376c5783f7a457a590b` |
| `denoise/df_dec.onnx` | 19,255,854 | `d961cec9e1992a5cd1bcc7c19d366e7ff490ff70ce7b0d9fbf4f5902e3eabd9a` |

9 个模型合计 389,443,830 B。MeanVC2 的 120 ms DiT 由上游权重导出为流式 TorchScript（`meanvc2_120ms_40ms_dit.pt`），fbank 由 torchaudio Kaldi fbank 导出（`native/tools/export_dit_torchscript.py`、`export_fbank.py`）；DeepFilterNet3 官方 low-latency ONNX 由开发脚本改为四张有状态流式图。导出/派生脚本不进发布包。获取模型请按上游 MeanVC2、DeepFilterNet 的说明和许可见，或直接从发布用 `models.zip` 中取用（许可与该 ZIP 一并分发）。

`onnxruntime.dll` 1.22.0：12,418,080 B，SHA-256 `579b636403983254346a5c1d80bd28f1519cd1e284cd204f8d4ff41f8d711559`。**必须有一份与 portable 根的 `panda_host.exe` 同目录**；`runtime\ort\onnxruntime.dll` 为完整 runtime 另存一份。原因是 Windows 的 DLL 搜索顺序里 System32 先于 PATH，系统自带的旧 1.17.1 会盖掉子目录里的 1.22 并报 API 22 不可用。

## 5. 构建

在 `<repo>` 根执行（CMake 在 PATH 中，或换成自己的完整路径）。宿主默认从 `.tools/libtorch` 找 LibTorch、从 `.tools/ref/ort/extracted/onnxruntime-win-x64-1.22.0` 找 ORT SDK；不在这些位置时用参数指定。

```powershell
# 原生宿主 + 原生测试
cmake -S native -B build/native-msvc -G "Visual Studio 17 2022" -A x64 -DPANDA_ORT_ROOT="<ort>"
cmake --build build/native-msvc --config Release --parallel 8
ctest --test-dir build/native-msvc -C Release --output-on-failure

# Qt 桌面 + C++ 测试
cmake -S . -B build/windows-msvc-desktop -G "Visual Studio 17 2022" -A x64 -DCMAKE_PREFIX_PATH="<qt>" -DPANDA_BUILD_DESKTOP=ON
cmake --build build/windows-msvc-desktop --config Release --parallel 8
ctest --test-dir build/windows-msvc-desktop -C Release --output-on-failure
```

- 原生构建需要 `TorchConfig.cmake` 能找到 LibTorch。默认探测 `<repo>/.tools/libtorch`；否则把它所在目录加入 `-DCMAKE_PREFIX_PATH`。`-DPANDA_ORT_ROOT=<ort>` 需要 `<ort>/include/onnxruntime_cxx_api.h` 与 `<ort>/lib/onnxruntime.lib`。
- 桌面构建的 GUI 目标名是 `panda_desktop`（开发输出 `panda_desktop.exe`），另有 `panda_launcher`（输出 `panda_launcher.exe`）。打包时分别改名为 `panda_desktop_app.exe` 与 `panda_desktop.exe`。
- 若测试或程序报找不到 DLL，先把 `<qt>/bin` 与 `<torch>/lib`（以及 ORT 的 DLL 目录）加入当前进程 PATH；打包版由引导器/`Start-Panda.cmd` 处理，不需要手配。
- 开发运行：

```powershell
.\scripts\run_dev_desktop.ps1 -QtRoot "<qt>" -MeanVC2Root "<meanvc2>" -VoicesRoot "<voices-root>"
```

  脚本设置 `PANDA_HOST`、`PANDA_MEANVC2_ROOT`、`PANDA_VOICES_ROOT` 和 PATH，然后启动开发构建的 Qt GUI。`<voices-root>` 是包含 `<id>/manifest.json` 的目录；不传时脚本使用自己的默认目录。脚本不设置也不使用任何 Python 变量。

## 6. 测试

```powershell
ctest --test-dir build/windows-msvc-desktop -C Release --output-on-failure
ctest --test-dir build/native-msvc -C Release --output-on-failure

# 只用于旧的 Python 参考实现，需要另备其环境
$env:PYTHONPATH = "$PWD/python/src"
python -m unittest discover -s tests -p "test_*.py"
```

桌面配置的 CTest 共 6 项：`panda_core_tests`、`panda_pack_model_tests`、`panda_device_list_tests`、`panda_worker_protocol_tests`、`panda_session_store_tests`、`panda_realtime_preview_tests`。原生 CTest 共 4 项：`panda_native_core_tests`、`panda_native_dsp_tests`、`panda_native_denoise_tests`、`panda_native_tail_tests`。

| 测试 | 覆盖内容 |
| --- | --- |
| `panda_core_tests` | 版本一致性、WAV 往返、safetensors/npy 解析、modelstore 基础。 |
| `panda_pack_model_tests` | 音色包扫描/过滤与显示名、安装/覆盖/删除、图标与参考音频角色等。 |
| `panda_device_list_tests` | `--devices-json` 解析、虚拟声卡标记、设备回退。 |
| `panda_worker_protocol_tests` | 实时参数组装、base64 设备名、控制行。 |
| `panda_session_store_tests` | 设置持久化和范围校验。 |
| `panda_realtime_preview_tests` | 参考音频试听的播放/暂停/继续/切换/结束/错误状态，以及重连状态。 |
| `panda_native_core_tests` | WAV / safetensors / spk_emb 解析边界。 |
| `panda_native_dsp_tests` | 重采样、soft limiter、噪声门、JitterBuffer（59 用例 / 54,027 断言）。 |
| `panda_native_denoise_tests` | DeepFilterNet3 组件：延迟、旁路、门控、任意分块、oracle 对齐、RTF 等。 |
| `panda_native_tail_tests` | 停止/flush 的尾音保留与监听缓冲排空（模拟音频时钟，真 MeanVC2 模型）。 |

**最近一次本地结果（2026-12-19）：** 桌面 CTest **6/6** 通过（`panda_realtime_preview_tests` 10/10、`panda_pack_model_tests` 22 passed）；原生 CTest **4/4** 通过（`panda_native_denoise_tests` 1,091 项检查、`panda_native_tail_tests` 7/7）；旧 Python unittest **197** 项通过。最终发布前这些需要在对应构建上重跑，以发布记录为准。

## 7. 运行与调试

常用宿主命令（开发构建）：

```powershell
$host = "build\native-msvc\Release\panda_host.exe"
& $host --version
& $host --devices-json
& $host --mic-level --input-device <index>

# 离线转换：输入要求 16 kHz mono PCM16；输出也是 16 kHz PCM16
& $host --convert --meanvc2-root "<meanvc2>" --spk-emb "<voices>\testfemale\assets\spk_emb.npy" `
    --source-wav "<in.wav>" --output-wav "<out.wav>" --threads 4

# 实时服务（桌面就是这样启动宿主的；也可手工用 stdin JSON 控制）
& $host --meanvc2-root "<meanvc2>" --voice-pack "<voices>\testfemale" --input-device <in-index> --output-device <out-index>
# 可选降噪：加 --denoise --denoise-level strong|balanced|gentle --denoise-threads 2
```

`--convert` 还接受 `--dit-weights <safetensors>`、`--dit-model`、`--fbank-model`、`--vc-steps`、`--seed`、`--warmup-chunks`。实时模式还接受 `--input-device/--output-device/--monitor-device`、`--input-name[-b64]/--output-name[-b64]/--monitor-name[-b64]`、三个增益、`--noise-gate-db`、`--limiter-ceiling`、`--prefill-chunks`、`--max-backlog-chunks`、`--denoise`、`--denoise-level`、`--denoise-model-dir`、`--denoise-threads`、`--dit-weights`。完整列表以 `panda_host.exe --help` 为准。

- 环境变量：`PANDA_HOST`（宿主路径）、`PANDA_MEANVC2_ROOT`（模型根）、`PANDA_VOICES_ROOT`（音色包目录）。打包引导器和 `Start-Panda.cmd` 都会把这些设到自身目录；开发脚本会设置成开发路径。
- 界面日志：`%TEMP%\panda_events.log`，入口是「常规设置 → 打开日志文件」。宿主错误走 stderr；协议行走 stdout。
- 排队/重配慢时先看 `[panda.metrics]` 的 `buffer_ms`、`processing_ms`、`mean_ms`、`underrun_frames`、`trimmed_frames`。设备延迟字段目前为 0，不是实测的端到端延迟。

## 8. 进程协议（桌面 ↔ 宿主）

stdout 每行是 `[panda.<类型>] <JSON>`（`[panda.ready]` 无 JSON）；stderr 是 UTF-8 诊断。主要行：

- `[panda.progress] {"percent":5}` → 72 → 88 → 100；之后 `[panda.ready]`。
- `[panda.metrics] {...}`：每产出一个非空转换块发一行。
- `[panda.voice] {"ok":true}`：切换音色包成功。
- `[panda.flush] {"ok":true,"drained":true,"queue_drained":true,"underrun_frames":0,"dropped_frames":0}`。
- `[panda.level] {"rms":…,"peak":…,"clipped":false}`：仅 `--mic-level` 模式，约每 80 ms 一行。
- `--devices-json` 直接输出一个 JSON 对象：`hostapis`、`default: [输入索引, 输出索引]`、`devices: [{index,name,hostapi,is_virtual,max_input_channels,max_output_channels}]`。

stdin 是逐行 JSON 对象。未知键忽略；坏 JSON 在 stderr 报错但不退出；stdin EOF 当作 `flush`。

| 键 | 值 | 行为 |
| --- | --- | --- |
| `output_gain_db`、`input_gain_db`、`monitor_gain_db` | number（dB） | clamp 到 [-24, 12]；下一回调生效，不重开流。 |
| `gate_enabled`、`gate_db` | bool、number（dB） | 输入噪声门；阈值 clamp 到 [-90, -10]；实时生效。 |
| `output_muted` | bool | 主输出设备清零但继续排空/统计；不影响监听。 |
| `input_device`、`output_device`、`monitor_device` + `*_device_name` | int、UTF-8 string 或 null | 变化触发重配；真正打开哪个设备由 `*_device_name` 决定，索引用于比较/回退。 |
| `voice_pack` | path | 读取新包并切换；成功 `[panda.voice]`，失败保留旧音色。 |
| `denoise`、`denoise_level` | bool、`strong` / `balanced` / `gentle` | 变化触发重配；`strong` 不限衰减（100）、`balanced` 12 dB、`gentle` 6 dB；重建失败则继续无降噪。 |
| `prefill_chunks`、`max_backlog_chunks` | int | clamp 到 [0,8] / [2,32]，且 backlog 至少 prefill+1；重建 JitterBuffer。默认 1 / 6。 |
| `flush` | true | 平滑收尾并退出 0；见 §2.3。 |

`--denoise-threads` 默认 2，`--denoise` 默认关闭。`--denoise-level` 默认 `strong`。启动参数里的 `--input-device <index>` 等索引来自同一次 `--devices-json` 枚举；热插拔后先重新枚举。

`[panda.metrics]` 常用字段：`chunk`、`processing_ms`、`chunk_ms`（160.0）、`buffer_ms`、`overrun`、`mean_ms`、`max_ms`、`starved_reads`、`underrun_frames`、`dropped_frames`、`trimmed_frames`、`input_dropped`、`prefill_frames`、`prefill_reads`、`resume_reads`、`input_rms/peak/clipped`、`output_rms/peak/clipped`、`denoise_active`、`denoise_bypass`、`denoise_latency_ms`，以及占位的 `input_latency_ms` / `output_latency_ms` / `device_block_ms`（均为 0.0）。

## 9. 模型加载、降噪与音色包

- 模型根（`--meanvc2-root`）布局和哈希见 §4.1；模型全部明文，没有 `.enc`。`--dit-model` / `--fbank-model` 可覆盖默认 DiT / fbank 路径。
- 音色包：宿主通过 `--voice-pack <dir>` 找到 `<dir>/assets/spk_emb.npy`（也可 `--spk-emb` 直接指定），经导出的 `encode_speaker` 算出 DiT 的 `gtm_k` / `gtm_v`。如果包里有 `assets/dit.safetensors`，按 103 个张量名/shape 严格覆盖基础 scripted DiT（F32/F16/BF16 → F32）；缺键/多键/shape 不符/非浮点都会拒绝，保留旧权重。成功切换只重载 DiT 并重算音色条件，不重载 ASR/Vocos。
- 包格式、校验与制作在 [VOICE_PACK_GUIDE.md](VOICE_PACK_GUIDE.md)。不要在这里再抄一份字段表。
- 可选降噪：`Dfn3Denoiser` 在 48 kHz 采集回调里同步调用 ONNX Runtime；输入输出同帧数，固定算法延迟 20 ms（960 样本）。能量门默认在块电平 ≥ -55 dBFS 时解除旁路、< -65 dBFS 连续 10 块（100 ms）后旁路；旁路时不调用 ONNX，但仍保持同一时间轴。三档由 `--denoise-level` / `denoise_level` 控制。
- 启动时 `--denoise` 会新建 4 个 ORT 会话；`--denoise-threads` 默认 2（实时链路里 4 线程与 LibTorch 抢 CPU）。运行中切换会先停流、排空，再重建或销毁 denoiser；失败在 stderr 记录并继续无降噪运行。
- `Dfn3Denoiser` 接收路径的宽字符编码修复已包含在当前源码：非 ASCII 安装路径下启用降噪必须回归测试。

## 10. 打包与发布

发布由 `scripts/package_native_windows.ps1` 生成到 `dist/`：

- `Panda-2.0.0-Windows-x64-portable.zip`（顶层 `Panda-2.0.0\`）
- `Panda-2.0.0-Windows-x64-runtime.zip`（顶层 `runtime\`）
- `Panda-2.0.0-Windows-x64-models.zip`（顶层 `models\`）
- `Panda-2.0.0-Windows-x64-SHA256SUMS.txt`（只列这三个 ZIP）

**不要在仓库文档里写死最终 ZIP 字节数或 SHA-256**：文档在包内，改了文档就会改 ZIP 哈希，形成循环。README/CHANGELOG 写“以 `Panda-2.0.0-Windows-x64-SHA256SUMS.txt` 与发布页为准”。2026-12-19 的 staging 规模供参考（重打后会略变）：portable 41 文件 / 约 18.69 MB 解压，runtime 1,387 文件 / 375,009,837 B，models 24 文件 / 390,012,101 B，三包解压合计约 783.7 MB。

### 10.1 三个 ZIP 里有什么

- **portable**：`panda_desktop.exe`（引导器）、`panda_desktop_app.exe`（Qt GUI）、`panda_host.exe`、app-local `onnxruntime.dll`、`Start-Panda.cmd`、`portable` 标记、`BUILD-INFO.txt`（仅版本/角色/相对信息，不含本机路径或私有 id）、根目录 README/CHANGELOG/LICENSE/NOTICE；`docs/`（DEVELOPMENT、THIRD_PARTY_NOTICES、VOICE_PACK_GUIDE、RESPONSIBLE_USE、`notices/`、`images/` 最终截图）；`voices/testfemale/`（小晴）与 `voices/README.txt`；以及 `runtime/`、`models/` 的占位 README。
- **runtime**：`runtime/qt/bin/`（Qt6 DLL、QML 模块、平台/图片/多媒体插件、FFmpeg 等，由 windeployqt 部署；包含 QtQuick.Effects 与 Effects 插件、Qt6Multimedia、multimedia 的 ffmpeg/windowsmedia 插件）、`runtime/torch/`（LibTorch 9 个 DLL）、`runtime/ort/onnxruntime.dll`、`runtime/crt/`（MSVC 运行库）、`README.txt`，以及根 `LICENSE`、`NOTICE`、`docs/notices/`。**不含任何 exe。**
- **models**：MeanVC2 四件 + DeepFilterNet3 五件（共 9 个明文模型，389,443,830 B）+ `models.sha256`（9 行）+ `README.txt`，以及根 `LICENSE`、`NOTICE`、`docs/notices/`。

三个公开 ZIP 的根目录**各自**都带 `LICENSE`、`NOTICE` 和 `docs/notices/`（`third_party/notices` 全部文件，加上 nlohmann 的许可副本）。它们不是只在 portable 里。

旧 `dist\Panda-2.0.0-Windows-x64-voices.zip` 会在打包时被移到 `.tools/archive/legacy_voices/`；最终 `dist/` 不再有它。私有本地包由 `scripts/package_private_voices.ps1` 输出到 `local_private_voices\`（被 git 忽略、不进 dist、不进公开校验和），不要写进公开文档。

### 10.2 打包脚本参数

`scripts/package_native_windows.ps1` 的常用参数：`-QtRoot`、`-DesktopBuild`（默认 `build\windows-msvc-desktop`）、`-NativeBuild`（默认 `build\native-msvc`）、`-MeanVC2Root`、`-OrtRoot`、`-DenoiseModelDir`、`-VoicePackSource`（默认 `.tools\real_voices`）、`-BuiltinVoiceId`（默认 `testfemale`）、`-LauncherExe`、`-VcRuntimeDir`、`-OutputDirectory`（必须在仓库 `dist\` 下）、`-PublicImages`（最终被 README 引用的图片文件名清单）、`-SkipZip`、`-AllowMissingDocs`（只用于演练）。

- 严格模式会校验 `docs/` 下的 `DEVELOPMENT.md`、`THIRD_PARTY_NOTICES.md`、`VOICE_PACK_GUIDE.md`、`RESPONSIBLE_USE.md` 都存在，以及 `-PublicImages` 列出的图片都在；stage 的 docs/images 集合必须与清单一致，**旧图不会被整目录带入**。清单为空且不是演练会报错。
- 校验 9 个模型与 `onnxruntime.dll` 的固定 SHA-256；校验 `voices` 只有 `testfemale`，逐个核对 manifest 的 size/SHA-256，无多余文件；缺失或不符即中止。
- 复制引导器 → `panda_desktop.exe`、Qt GUI → `panda_desktop_app.exe`；校验两者不同且 launcher 不导入 Qt；对 `Start-Panda.cmd` 做必需行检查。
- 生成 `models/models.sha256`、`BUILD-INFO.txt`、三个 ZIP 与只有三行的 `SHA256SUMS.txt`。
- 旧 `voices.zip` 的归档、旧 `dist/` 的清理由打包流程处理；最终 `dist/` 只留公开三包。不要手工把其它音色包复制进 `dist` 或 portable 的 `voices/`。

### 10.3 发布前检查

1. 重建桌面与宿主，重跑桌面 CTest、原生 CTest、旧 Python unittest；记录实际数字。
2. 文档定稿并确认 `-PublicImages` 清单。保存/引用新截图到 `docs/images/`；**旧的 `after_*.png`、`native_*.png` 等旧界面截图不保留在公开包中**。README 只引用清单内的文件名。
3. 按 README 在干净进程环境解压三包：直接启动 `panda_desktop.exe`（引导器）和等价的 `Start-Panda.cmd` 各验证一次；检查窗口标题、响应、界面加载的 Qt/QML 模块来自包内、音色库读到一个 `testfemale` 且显示“小晴”。
4. 宿主：`--version` = `panda_host 2.0.0`；`--devices-json` exit 0；`--convert`、无降噪 live、开启 balanced 降噪 live（含中文路径）、`--denoise` 失败/成功路径。
5. 核 `SHA256SUMS.txt` 只有三个 ZIP，哈希与文件一致；核 `models/models.sha256` 9/9；核三包各自含 `LICENSE`、`NOTICE`、`docs/notices/`；核 `BUILD-INFO.txt` 不含本机绝对路径/私有包 id；核 `dist/` 无 voices ZIP。
6. 扫描三包：无 Python/conda/WavLM/ECAPA/`.enc`、无私有包名或 id、无旧界面图、无 `local_private_voices` 内容。公开 README/CHANGELOG/docs 通过私有词表 grep。
7. 只有用户明确同意才 commit/push；不要上传 `build/`、`.tools/`、`deps/`、`dist/`、`local_private_voices/` 等本地产物。

## 11. 验证记录（截至 2026-12-19）

| 项目 | 结果 | 备注 |
| --- | --- | --- |
| 桌面 CTest | 6/6 通过 | `panda_realtime_preview_tests` 10/10；`panda_pack_model_tests` 22 passed。 |
| 原生 CTest | 4/4 通过 | denoise 1,091 项检查；tail 7/7；DSP 59 用例、54,027 断言。 |
| 旧 Python unittest | 197 项通过 | legacy；原生客户端不依赖。 |
| 数值对照（早先构建） | 同在 55,360 帧 PCM16：corr 0.99999994，MAE 1.03e-5，最大绝对误差约 9.1e-4 | 与 Python 参考对照，包含 PCM16 量化误差。 |
| 干净进程环境直接启动（staging 临时布局） | `panda_desktop.exe` → `panda_desktop_app.exe` → `panda_host.exe --mic-level`；窗口标题“熊猫变声器”、Responding=True；132 个加载模块中 32 个来自包内（Qt/QML 均来自 `runtime\qt\bin`）；日志读到 1 个音色 testfemale；`Start-Panda.cmd` 等价入口同样成功 | 本机隔离干净进程环境；路径包含空格、中文、括号、`&`；不是第二台新电脑。 |
| 干净环境宿主 | `--version` = `panda_host 2.0.0`；`--devices-json` exit 0；`--convert` 用 testfemale 参考音频输出 110,764 B、load 1.29 s、RTF 0.427；无降噪 live 8 s：ready 3.16 s、56 指标、0 欠载/丢弃、exit 0、stderr 空、buffer 100–340 ms；balanced 降噪 6 s：ready 6.02 s（当时有并行编译负载，不作性能承诺）、42 指标、exit 0、stderr 82 B 仅启用日志、0 欠载/丢弃 | 真实 WASAPI；ready 后立即 `output_muted` 保护听力。 |
| 静态依赖 | 115 个 PE 导入闭包 0 缺失；windeployqt 干跑文件集与现有 `runtime\qt\bin` 一致；含 QtQuick.Effects/Effects、Qt6Multimedia、FFmpeg 5 DLL、QuickControls2/Templates2/Dialogs/Layouts/Shapes/Svg 等 | 覆盖 DWM 圆角后的构建。 |
| 30 分钟实时长稳（降噪关闭，旧基线） | 1800.07 s，11,254 条指标，exit 0，stderr 0；0 underrun / 0 starved / 0 dropped；MeanVC2 均值 44.5 ms、最大 302.3 ms（20/11254 条 >160 ms，未欠载）；buffer 100–550 ms；工作集约 504 MB、峰值 506.57 MB | 基线包在接入降噪之前、旧布局；**2.0.0 公开三包和开启降噪都没有重跑 30 分钟**。 |
| 降噪组件 | oracle 对齐 max abs diff 2.08151e-7；夹具 SI-SDR 8.38 → 19.04 dB；固定延迟 20 ms；旁路时 0 次推理调用 | 见 `panda_native_denoise_tests`。 |

**未覆盖 / 不要声称：** 第二台新电脑上的完整验收；Windows 10 实机；VB-CABLE 双向路由；设备热插拔/独占/睡眠恢复矩阵；开启降噪的 30 分钟长稳或全场景听感；真实微调权重；主观相似度评分；最终重打后三包的全部验收（需在最终包上重做，结果以发布记录为准）。

## 12. 故障排查（开发）

| 现象 | 处理 |
| --- | --- |
| `panda_host.exe` 或测试报缺 DLL（`0xC0000135` / `-1073741515`） | 开发时把 `<qt>/bin`、`<torch>/lib`（必要时 ORT DLL）加入 PATH；打包版用引导器或 `Start-Panda.cmd`。 |
| `The requested API version [22] is not available...1.17.1` | 加载到了 System32 的旧 `onnxruntime.dll`。确认 `panda_host.exe` 同目录有 12,418,080 B、SHA-256 `579b6364…1559` 的 ORT 1.22；只用 `runtime\ort` 加 PATH 不够。 |
| 引导器双击后提示缺件 | 三 ZIP 是否解压到同一个 `Panda-2.0.0` 目录；确认 `panda_desktop_app.exe`、`panda_host.exe`、`runtime\qt\bin\Qt6Core.dll`、`models\preprocess\ckpts\fastu2pp_160ms.pt`。再试 `Start-Panda.cmd` 看具体提示。 |
| 打包报模型哈希不符 | 检查 `-MeanVC2Root` / `-DenoiseModelDir` / `-OrtRoot` 是否指向 §4.1 的版本；不要绕过哈希校验。 |
| 打包报缺文档或图片 | 确认 `docs/VOICE_PACK_GUIDE.md`、`docs/RESPONSIBLE_USE.md`、`docs/DEVELOPMENT.md`、`docs/THIRD_PARTY_NOTICES.md` 存在；用 `-PublicImages` 给出最终截图名单。 |
| 音色包不出现或被拒 | 看 `manifest.json` 与 `files` 大小/SHA-256；对照 [VOICE_PACK_GUIDE.md](VOICE_PACK_GUIDE.md) 的错误表。 |
| 中文目录下旧版 `--denoise` 找不到模型目录 | 用当前源码重建宿主（宽路径修复已在）；仍复现则记录 stderr 与路径。 |
| CTest 失败但直接运行可执行文件通过 | 把 Qt bin / LibTorch lib 加进 PATH；确认新构建的 exe 已覆盖旧输出。 |
| 宿主卡住不退出 | 看 `[panda.flush]` 是否到达；`drained`/`queue_drained` 是否为 true；检查输出/监听设备是否还在。桌面有超时兜底。 |

## 13. 相关文档

- [README](../README.md)：安装、使用、已知限制
- [VOICE_PACK_GUIDE.md](VOICE_PACK_GUIDE.md)：音色包格式与制作
- [RESPONSIBLE_USE.md](RESPONSIBLE_USE.md)：使用伦理与同意
- [CHANGELOG](../CHANGELOG.md)：用户可见变化
- [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)：第三方组件与许可
