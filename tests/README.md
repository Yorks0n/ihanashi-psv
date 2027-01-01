# 《传述之魔女》PSV 逐章节 Vita3K 自动化测试套件

本套件按游戏真实游玩顺序覆盖全部 **5 大章节 / 159 个场景**，分批启动本机 `Vita3K`（`IHAN00001`）执行自动化推进、日志审计、逐场景实机截屏与章节拼图生成。

## 章节划分（`chapters.json`）

| 脚本 | 章节 | 场景范围 | 场景数 |
| :--- | :--- | :--- | :---: |
| `./test_01_prologue.sh` | `01_prologue` 序章 | `akari__0` ~ `akari__5_2_2_route_select` | 15 |
| `./test_02_akari.sh` | `02_akari` 明篇正文 | `akari__6` ~ `akari__19` | 27 |
| `./test_03_tsumugi.sh` | `03_tsumugi` 紬篇全章 | `tsumugi__2_1` ~ `tsumugi__2_12` | 28 |
| `./test_04_riru.sh` | `04_riru` 莉露篇全章 | `riru__3_0` ~ `riru__4_31` | 58 |
| `./test_05_truth_extra.sh` | `05_truth_extra` 真相篇+后记 | `truth__jobun` ~ `postscript` | 31 |
| `./test_all_chapters.sh` | 全部 5 章节顺序回归 | 全量 159 场景 | 159 |

## 用法示例

```bash
cd tests

# 1. 先预览执行计划（不启动 Vita3K）
python3 run_vita3k_chapters.py --chapter all --dry-run

# 2. 逐章节运行（每次每批默认跑 8 个场景，可调 --batch-size / --timeout）
./test_01_prologue.sh
./test_02_akari.sh
./test_03_tsumugi.sh
./test_04_riru.sh
./test_05_truth_extra.sh

# 3. 一次跑完全部章节
./test_all_chapters.sh --batch-size 8 --timeout 120
```

## 输出产物

每次运行都会在 `tests/runs/<YYYYMMDD-HHMMSS>/` 下生成：
- `REPORT.md` & `report.json`：章节/批次通过率、耗时、未加载场景与引擎错误汇总
- `<chapter>/contact_sheet.png`：该章节全部实机截屏 4 列拼图总览（疑似黑帧自动高亮标注）
- `<chapter>/batch_XX/vita3k.log`：每批完整 Vita3K 日志
- `<chapter>/batch_XX/shots/*.png`：各场景 960×544 实机渲染截屏

> 安全机制：内置文件锁防并发覆盖 `autotest.txt`，并在每批结束后（含 `Ctrl+C` 中断）自动清理 `ux0/data/IHAN00001/autotest.txt`，不影响日常手动打开 Vita3K 游玩。
