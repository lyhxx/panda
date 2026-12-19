# License Texts and Notices

This directory holds the license texts and attribution notices for the
third-party components distributed with the Panda native Windows release.
The single source of truth for what is shipped, where it is shipped, and under
which license is `docs/THIRD_PARTY_NOTICES.md` at the repository root. This
README only maps the files kept here.

## How these files reach recipients

`scripts/package_native_windows.ps1` (function `Copy-LicenseBundle`) copies
`LICENSE` and `NOTICE` to the archive root and every file in this directory
(not duplicate copies of the root `LICENSE`/`NOTICE`) into `docs/notices/`
of **all three** public archives: `Panda-<version>-Windows-x64-portable.zip`,
`Panda-<version>-Windows-x64-runtime.zip` and
`Panda-<version>-Windows-x64-models.zip`. Each archive therefore carries
its own complete license bundle and does not depend on the recipient also
downloading another archive. The packager mirrors exactly the files in this
directory (currently 71 files, including this README and
`UPSTREAM-SOURCES.md`); it does not create duplicate copies.

The packager validates that `LICENSE` and `NOTICE` exist at the root of each
archive and that every file in this directory is present in each archive's
`docs/notices/` with the same SHA-256 as here. It also fails closed when a
name in its `$requiredNoticeFiles` list is missing. When notice files are
added or renamed, keep this README and `$requiredNoticeFiles` in sync.

No legacy voices archive is public: the public 2.0.0 release consists only of
the portable, runtime and models archives. The portable archive includes only
the built-in test voice pack `voices/testfemale/` ("小晴"); the other locally
authored voice packs are private and are not distributed.

## Inventory

| File(s) in this directory | Component / version | License / nature | Notes |
| --- | --- | --- | --- |
| `qt-LGPL-3.0.txt` | Qt 6.8.3 (© The Qt Company Ltd. and contributors) | LGPL-3.0-only | LGPLv3 text; used under the LGPL option (Qt also offers GPL and commercial options). |
| `qt-GPL-3.0-only.txt` | Qt 6.8.3 / LGPLv3 combination | GPL-3.0-only | GPLv3 full text; LGPLv3 section 4(b) requires a copy of the GNU GPL together with the LGPL text. |
| `qt-6.8.3-third-party-notices.txt` | Qt 6.8.3 embedded third-party components | Attribution index (various permissive licenses) | Generated from Qt's official SPDX SBOMs shipped in `.tools/Qt/6.8.3/msvc2022_64/sbom/`. |
| `qt-6.8.3-LICENSE-*.txt` (42 files) | Qt 6.8.3 third-party components | Official license texts published by Qt | Verbatim texts from qtbase / qtdeclarative / qtmultimedia / qtsvg / qtshadertools tag `v6.8.3` `LICENSES/` directories. |
| `ffmpeg-LICENSE.md`, `ffmpeg-COPYING.LGPLv2.1.txt`, `ffmpeg-NOTICE.txt` | FFmpeg 7.1 libraries (avcodec-61, avformat-61, avutil-59, swresample-5, swscale-8) | LGPL-2.1-or-later | Dynamically linked DLLs deployed with Qt 6.8.3; binary string and configuration show LGPL 2.1-or-later with no GPL/nonfree flags. |
| `mesa-llvmpipe-NOTICE.txt` | Mesa 3D llvmpipe (`opengl32sw.dll`) | MIT and Boost Software License 1.0 (with Khronos MIT-style text), per Qt's attribution page | Official Qt 6.8 attribution text for the Windows `opengl32sw.dll` software renderer. |
| `microsoft-D3Dcompiler-47-NOTICE.txt` | Microsoft D3DCompiler 47 (`D3Dcompiler_47.dll` 6.3.9600.16384) | Microsoft proprietary redistributable | Copyright/owner/source notice; not open source. |
| `microsoft-VC143-CRT-NOTICE.txt` | Microsoft Visual C++ 2022 14.44 runtime (10 app-local DLLs in `runtime\crt\`) | Microsoft proprietary redistributable terms | File list and source; not open source. |
| `pytorch-BSD-3-Clause.txt` | PyTorch / LibTorch 2.5.1+cpu | BSD-3-Clause plus third-party attributions | Official upstream LICENSE (108 third-party sections: fbgemm, XNNPACK, cpuinfo, kineto, protobuf, onnx, eigen, libuv, etc.). |
| `pytorch-NOTICE.txt` | PyTorch 2.5.1+cpu | PyTorch NOTICE | From official torch 2.5.1+cpu distribution metadata. |
| `asmjit-LICENSE.txt` | AsmJit (`asmjit.dll` bundled with LibTorch) | Zlib | Copyright (c) 2008-2025 Petr Kobalicek (upstream master LICENSE.md). |
| `onednn-LICENSE.txt`, `onednn-THIRD-PARTY-PROGRAMS.txt` | oneDNN (bundled inside LibTorch `torch_cpu.dll`) | MIT plus third-party programs notice | Copied from LibTorch `share/doc/dnnl/`. |
| `intel-openmp-NOTICE.txt` | Intel OpenMP runtime (`libiomp5md.dll`, `libiompstubs5md.dll` in LibTorch) | Intel terms - official text NOT yet obtained | Records identity/provenance and the documentation limitation; see the file and THIRD_PARTY_NOTICES. |
| `onnxruntime-MIT.txt`, `onnxruntime-ThirdPartyNotices.txt` | ONNX Runtime 1.22.0 (Microsoft) | MIT plus Microsoft third-party notices | `onnxruntime.dll` is app-local in the portable archive root and also in `runtime\ort\`. |
| `miniaudio-MIT-0.txt` | miniaudio v0.11.26 (David Reid) | MIT-0 (project elects MIT-0; upstream also offers Public Domain) | Header `native/third_party/miniaudio.h` compiled into `panda_host.exe`; unmodified. |
| `nlohmann-json-MIT.txt` | nlohmann/json 3.12.0 (Niels Lohmann) | MIT | Header `third_party/nlohmann/nlohmann/json.hpp` compiled into native executables. |
| `feather-icons-MIT.txt` | Feather Icons (© 2013-2023 Cole Bemis) | MIT | A subset of paths in `desktop/qml/components/Icon.qml` is taken or adapted from Feather Icons; attribution and modification note in THIRD_PARTY_NOTICES. |
| `vocos-MIT.txt` | Vocos (© 2023 Charactr Inc.) | MIT | Vocos checkpoint `models\ckpts\vocos\vocos.pt`. |
| `meanvc2-Apache-2.0.txt`, `meanvc2-NOTICE.txt` | MeanVC2 (ASLP-lab; commit `13acf84c1bf135ea5edad9c245b345289b06b33e`) | Apache-2.0 per upstream README | Standard Apache-2.0 text plus provenance/modification notice for the four MeanVC2-related model files. |
| `deepfilternet-LICENSE`, `deepfilternet-LICENSE-APACHE.txt`, `deepfilternet-NOTICE.txt` | DeepFilterNet3 low-latency ONNX (Hendrik Schröter; v0.5.6 / official `_ll` model archive) | Apache-2.0 OR MIT (dual) | Dual-license notice with MIT text; exact upstream Apache-2.0 text; provenance and, for the four derived ONNX graphs, the modification notice. |
| `python-PSF-2.0.txt` | Python (historical/development-only scripts) | PSF-2.0 | Python is **not** distributed in any public archive. This file is carried along solely as reference for legacy scripts and is not a shipped component. |
| `UPSTREAM-SOURCES.md` | - | Provenance record | Source URLs, versions/tags and SHA-256 of the downloaded/copied texts. |
| `README.md` | - | This index | Not a license text. |

## Project assets (not third-party licenses)

- The application logo (`desktop/assets/logo.svg` / `logo.png`) is original
  project artwork created for Panda.
- The voice-pack avatars (including the built-in "小晴" `assets/icon.png`) are
  original project artwork: hand-written SVG illustrations rendered locally.
- The built-in test voice pack `voices/testfemale/` contains a reference
  recording provided by the user, who confirmed that they own it or have
  obtained permission to distribute it with the main public package, plus a
  speaker embedding derived from that recording. It is not a third-party
  software component. Details are recorded in `voices/testfemale/LICENSES.json`.

## Maintenance rules

1. When adding, replacing or removing a bundled component/resource, update
   `docs/THIRD_PARTY_NOTICES.md` (versions, files, license, modification and
   linking notes), add/update the verbatim license text here, record its source
   and SHA-256 in `UPSTREAM-SOURCES.md`, and update the packager's
   `$requiredNoticeFiles` list if a new notice becomes mandatory.
2. Do not rewrite, truncate or re-encode upstream license texts. Factual
   notices authored by Panda (owner, provenance, modification statements) must
   be clearly identifiable and must not invent license text.
3. Do not publish when a required original text is missing or unresolved. The
   only currently known unresolved original text is the standalone Intel
   OpenMP runtime license for `libiomp5md.dll` / `libiompstubs5md.dll`,
   documented as a limitation in `intel-openmp-NOTICE.txt`; obtain the
   official text from Intel/PyTorch before commercial release.
4. After packaging, verify each of the three public ZIPs separately: root
   `LICENSE` and `NOTICE` present; `docs/notices/README.md` and all
   license files present; hashes match this directory; no legacy voices
   archive is in public `dist/`.