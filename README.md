# ihanashi-psv

> 《传述之魔女 / イハナシの魔女 / The Witch of the Ihanashi》PS Vita 原生高还原移植工程（方案 C：静态转译管线 + VitaSDK C++17 自研引擎）。

> [!IMPORTANT]
> **版权与免责声明**
> 本仓库**仅包含**自研的数据转换工具链、PS Vita 原生 C++ 引擎源码与自动化测试脚本，**不包含任何原游戏素材、剧情文本、音视频、商业字体或打包后的 `.vpk` 文件**。
> 使用本项目构建可运行的 PSV 安装包前，请先自行在 Steam 等正版渠道购买《传述之魔女》PC 版，并使用您本地的正版 `resources/app.asar` 进行构建。

---

## 一、移植方案与技术架构

经对 Steam PC 版（`V1.02C` / `ihanashi.chn`）分析，原作基于 **TyranoScript Ver5 + Electron** 封装（画布 `1280×720`，无 3D / 无 Live2D，脚本高度宏化）。由于 PS Vita（512 MB RAM）无法运行 Electron / Chromium，本项目采用**方案 C（原生高还原移植）**：

```mermaid
flowchart LR
    A["正版 PC app.asar<br/>(1.37 GB)"] --> B["01_extract_clean.py<br/>解包 + 去冗余脚本 + ASCII 映射"]
    B --> C["02_process_media.py<br/>960×544 缩放 / ≤2048px<br/>离线滤镜预烘焙 / OGG & 544p H.264"]
    B --> D["03_compile_script.py<br/>159 场景 .ks → IR JSON<br/>宏展开 + 零 JS 依赖编译"]
    B --> E["04_make_livearea.py<br/>生成 8-bit PNG LiveArea"]
    C & D --> F["06_verify_all.py & 07_pack_pak.py<br/>静态审计 + 合并为单文件 assets.pak"]
    F & E --> G["分离分发：<br/>ihanashi_psv_engine.vpk (~3 MB)<br/>+ ux0:data/IHAN00001/assets/ (~378 MB)"]
```

### 核心高还原与实机性能优化特性
* **分辨率与纹理安全**：`1280×720` → PSV 原生 `960×544`（0.75x 等比映射），自动处理 4 张超 `2048px` 大图（含洞穴竖向长图 `doukutsu_fukinuke.jpg` 与特大立绘），彻底避免显存上限崩溃。
* **零开销滤镜还原**：离线扫描全部脚本 `@filter` 组合，自动预烘焙 86 个静态滤镜变体（高斯模糊、灰度、怀旧、反色），PSV 端零 Shader 开销瞬间切换。
* **单文件归档 + 引擎与资源分离分发**：将 5,186 个零碎图片、语音、音频与剧本合并为 1 个 4 字节对齐无压缩索引归档 `assets.pak`（仅保留 `font/game.ttc` 与 2 个硬解 MP4 为独立文件）。支持 **~3 MB 纯引擎 VPK + 外置 `ux0:data/IHAN00001/assets/` 数据包** 分离分发，同时向下兼容传统一体式 VPK。
* **PSV 实机零卡顿切句优化**：
  * **无锁双后台 SDL2 预读线程**：脚本 VM 自动前瞻后续对话指令，在后台线程（独立 `FILE*` + 64KB 缓冲）提前解码接下来的语音 OGG 与背景/立绘图片；空闲帧自动预上传 VRAM 与预烘焙下句文字纹理，按 `○` 切句与快速连按均零主线程阻塞。
  * **字库常驻内存与 `O(1)` 排版**：启动时一次性将 22MB 中日字库读入内存（零闪存随机读），配合单字符宽度缓存与显存裁剪打字机，60fps 丝滑渲染。
  * **高还原平滑转场**：将灰度遮罩（`sun.jpg` 等）转为硬件可平滑淡出的 Alpha 混合贴图，完整还原两阶段 `bg_mask`（`[bmb]`/`[bmw]`）与 `layermode` 混合，杜绝黑影闪现与跨场景 1 帧空档。
* **全媒体瘦身与硬解**：总资源从 `1366 MB` 压至 `~352 MB`（全部 4,154 条音轨统一为 44.1 kHz OGG Vorbis；2 个 1080p 高码率 MP4 转为 PSV `SceAvPlayer` 硬件解码 960×544 H.264 Main L3.1 + 48 kHz AAC；WebM 闪光特效转为轻量叠加序列帧）。
* **完整引擎特性（`engine/src/`）**：
  * **演出**：背景交叉淡入/左右划入/`bg_mask` 遮罩过渡、5 层立绘自动排布与表情切换、前景图层与 `anim` 插值动画、`camera` 平移/缩放缓动（严格对齐 `kag.tag_camera.js` 坐标系）、`layermode` 混合叠层、震屏 `quake`/`loop_quake`、视角切换过场 `view_change`。
  * **排版与语音**：FreeType (`SDL2_ttf`) 黑边描边中文渲染、避头尾标点换行、`[ruby]` 注音、严格复刻 `voconfig` 4 位补零自增语音播放。
  * **系统界面**：启动社团 Logo、标题画面（通关自动切换二周目背景/BGM 与随机角色标题语音）、章节选择、50 格存读档、滑条设置、带**语音重播**的 Backlog 履历、CG 鉴赏（含双差分）、TRUTH 30 词条 9 阶段解锁树与全收集彩蛋、作者后记、制作人员表。

---

## 二、目录结构

```text
ihanashi-psv/
├── build_vpk.sh                  # 一键全流程构建脚本（从 app.asar 到 .vpk）
├── tools/                        # PC 端数据处理与剧本编译管线
│   ├── 01_extract_clean.py       # 解包 app.asar、剔除冗余废稿/日文备份、ASCII 映射
│   ├── 02_process_media.py       # 图片缩放、滤镜预烘焙、音视频批处理转码
│   ├── 03_compile_script.py      # TyranoScript (.ks) -> 高还原 IR JSON 编译器
│   ├── 04_make_livearea.py       # 生成 PSV 8-bit 索引 PNG LiveArea 气泡资源
│   ├── 05_stage_demo_assets.py   # 裁剪轻量试玩版资产（仅打包 Demo 章节）
│   ├── 06_verify_all.py          # 全量 159 场景静态完整性与断链审计
│   └── 07_pack_pak.py            # 合并零碎资源为 assets.pak 并输出 ZIP_STORED 极速 VPK
├── engine/                       # PS Vita 原生 C++17 引擎 (VitaSDK + SDL2)
│   ├── CMakeLists.txt            # VitaSDK 交叉编译与 VPK 打包配置
│   ├── sce_sys/livearea/contents/template.xml
│   └── src/
│       ├── main.cpp              # 60fps 主循环、PSV 手柄/触屏输入、可选 autotest 截屏钩子
│       ├── pak.{hpp,cpp}         # 单文件 assets.pak 索引读取与线程安全 SDL_RWops 子流
│       ├── common.hpp            # 逻辑/屏幕坐标映射与通用定义
│       ├── json.hpp              # 零依赖 C++17 JSON 解析与序列化
│       ├── assets.{hpp,cpp}      # LRU 纹理缓存池（控显存防 OOM）与滤镜解析
│       ├── audio.{hpp,cpp}       # BGM + 13 路 SE/ME + Voice 独立音量管理
│       ├── text.{hpp,cpp}        # 中文描边排版、避头尾换行与 Ruby 注音
│       ├── video.{hpp,cpp}       # PSV SceAvPlayer 硬件 MP4 播放 + 序列帧叠加
│       ├── vm.{hpp,cpp}          # Tyrano IR 虚拟机与 50 格存档快照
│       └── ui.{hpp,cpp}          # 原作全套系统菜单、CG 与 TRUTH 界面
└── tests/                        # 本机 Vita3K 逐章节自动化测试套件
    ├── chapters.json             # 按真实游玩顺序编排的 5 大章节 / 159 场景清单
    ├── run_vita3k_chapters.py    # 分批执行器（日志审计、截屏转 PNG、黑帧检测、拼图与报告）
    ├── test_01_prologue.sh ~ test_05_truth_extra.sh
    ├── test_all_chapters.sh
    └── README.md
```

---

## 三、环境准备与构建步骤

### 1. 环境依赖（macOS / Linux）
* **Python 3.10+** 及 `Pillow`（`pip install pillow`）
* **FFmpeg**（支持 `libvorbis` / `libx264` / `aac`）
* **CMake** & **Ninja**
* **VitaSDK** 及标准库（含 `sdl2`、`sdl2_image`、`sdl2_ttf`、`sdl2_mixer`、`freetype`、`harfbuzz`、`libvorbis`、`libpng`、`libjpeg-turbo` 等，推荐通过 [vitasdk/vdpm](https://github.com/vitasdk/vdpm) 一键安装）：
  ```bash
  export VITASDK=$HOME/vitasdk
  export PATH="$VITASDK/bin:$PATH"
  ```
* 一份包含简中 + 日文字符的 TTF/TTC 字体（macOS 默认可使用 `/System/Library/Fonts/Hiragino Sans GB.ttc`，Linux 可使用 Noto Sans CJK / Source Han Sans）。

### 2. 一键构建完整版或 Demo `.vpk`

```bash
# 完整版（全 159 场景，同时产出分离式引擎 VPK、独立数据包与一体包）
./build_vpk.sh \
  --asar "/path/to/イハナシの魔女/resources/app.asar" \
  --font "/path/to/your-cjk-font.ttc"

# 轻量试玩版（仅序章+第一章，产出 build_demo/）
./build_vpk.sh \
  --asar "/path/to/イハナシの魔女/resources/app.asar" \
  --font "/path/to/your-cjk-font.ttc" \
  --demo
```

### 3. PSV 实机 / Vita3K 安装与版本更新说明（推荐分离模式）

引擎启动时按以下优先级自动查找游戏资源（且支持单文件级自动回退）：
1. `ux0:data/IHAN00001/assets/`（外置独立数据包，**推荐**）
2. `ux0:data/IHAN00001/`（兼容直接放置在数据根目录）
3. `app0:/assets/`（向下兼容传统一体式 VPK）

#### 首次安装（分离模式：3 MB 引擎 VPK + 外置数据包）
1. **安装引擎本体**：将 `ihanashi_psv_engine.vpk`（仅 ~3 MB，可从 GitHub Releases 下载或本地构建）传到 PSV，通过 **VitaShell** 安装（耗时约 1 秒）。
2. **拷贝数据包（仅需一次）**：使用自己的正版 Steam `app.asar` 运行构建脚本生成 `ihanashi_psv_data.zip`（约 378 MB），将其解压到 PSV 的 `ux0:data/IHAN00001/`，确认目录结构如下：
   ```text
   ux0:data/IHAN00001/
   ├── assets/
   │   ├── assets.pak              # 5,186 个图片/语音/BGM/剧本单文件归档 (~269 MB)
   │   ├── font/
   │   │   └── game.ttc            # 中日字库（可随时自行替换为喜欢的 TTF/TTC 字体）
   │   └── video/
   │       ├── end_jp_FIX2.mp4     # 544p 硬件解码片尾视频
   │       └── rap_jp_FIX.mp4      # 544p 硬件解码插曲视频
   ├── system.json                 # 自动生成：系统设置、CG/TRUTH 解锁进度
   └── save_00.json ~ save_49.json # 自动生成：50 格游戏存档
   ```
3. 返回 PSV 主界面点击《传述之魔女》气泡即可开始游玩。若未放置数据包就启动，引擎会弹出友好提示窗口说明目标路径。

#### 后续版本更新（存档与数据包 100% 保留）
* **已是分离模式用户**：下载新版 **3 MB** `ihanashi_psv_engine.vpk`，在 VitaShell 中直接覆盖安装即可（约 1 秒，**不会影响 `ux0:data/IHAN00001/` 中的存档和外置数据包**）。
* **从旧版一体式 VPK 升级**：
  * **方法 A（推荐转为分离模式）**：先将 `ux0:app/IHAN00001/assets/` 整个文件夹移动（或拷贝）到 `ux0:data/IHAN00001/assets/`，之后直接安装新版 3 MB `ihanashi_psv_engine.vpk` 覆盖旧版即可。
  * **方法 B（仅替换可执行文件）**：在 VitaShell 中直接用新版 `eboot.bin` 覆盖 `ux0:app/IHAN00001/eboot.bin`。
  * **方法 C（一体式全量覆盖）**：直接用新版 `ihanashi_psv.vpk`（~381 MB）覆盖安装。

#### 开发者快速出包（仅改了引擎 C++ 代码时）
无需重新打包资源，重新编译 `eboot.bin` 后执行以下命令即可在 **0.1 秒**内产出新的 3 MB Release 包：
```bash
cmake --build build_full --target eboot.bin
python3 tools/07_pack_pak.py --skip-pak --slim-vpk --build-dir build_full
# 输出：build_full/ihanashi_psv_engine.vpk (~3.17 MB)
```

> 也可按需分步单独运行 `tools/01_extract_clean.py` → `02_process_media.py` → `03_compile_script.py --mode <demo|akari|tsumugi|riru|truth|all>` → `06_verify_all.py` → `04_make_livearea.py`。

---

## 四、PSV 按键与触屏操作

支持 **PSV 物理按键 + 前置电容触屏** 双操作，存档保存在 `ux0:data/IHAN00001/`：

| 按键 / 触屏 | 功能 |
| :--- | :--- |
| `○` / 点击屏幕 | 推进对话 / 确认 |
| `×` | 取消 / 返回 |
| `△` / `Start` | 打开系统菜单（存读档 / 履历 / 设置 / 返回标题） |
| `□` | 隐藏 / 显示对话框（纯看图模式） |
| `L` | 打开对话履历（选中后按 `○` 可**重播该句语音**） |
| `R` | 切换快进（或按住快进） |
| `Select` | 游戏中切换自动阅读（Auto）；在章节选择 / TRUTH 界面按 `Select` 可临时切换全解锁（便于测试） |
| 对话框右下角 5 枚原生图标 | 触屏直达 Backlog / Auto / Save / Load / Menu |

---

## 五、Vita3K 逐章节自动化测试

将生成的 `.vpk` 安装到 Vita3K（Title ID：`IHAN00001`）后，可使用 `tests/` 下的自动化套件按章节执行回归测试（详见 [tests/README.md](tests/README.md)）：

```bash
cd tests
./test_01_prologue.sh      # 序章 (15 场景)
./test_02_akari.sh         # 明篇 (27 场景)
./test_03_tsumugi.sh       # 紬篇 (28 场景)
./test_04_riru.sh          # 莉露篇 (58 场景)
./test_05_truth_extra.sh   # 真相篇 + 后记 (31 场景)
# 或全量跑完 159 场景
./test_all_chapters.sh
```

测试产物自动输出至 `tests/runs/<timestamp>/`，包含 `REPORT.md`、`report.json`、每批完整 `vita3k.log`、逐场景 960×544 截屏及每章 4 列视觉拼图 `contact_sheet.png`。
