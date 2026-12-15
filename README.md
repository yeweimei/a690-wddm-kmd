# Adreno 690 (SC8280XP) Windows ARM64 自研 WDDM KMD

> 目标：为 HUAWEI MateBook E Go 2023（Snapdragon 8cx Gen 3 / Adreno 690 / SC8280XP，Windows 11 ARM64）实现自研内核态 WDDM 驱动，替代 `qcdxkm8280.sys`，逐步打通显示 + 3D，并配套 Mesa Turnip WDDM 后端。

## 当前阶段
Phase 1 最小里程碑完成：WDDM 2.0 render-only 骨架在 MateBook 的 `ROOT\A690KMD` 根枚举测试设备上启动成功（PnP OK，Dxgkrnl 枚举出自研适配器，原厂 GPU 未受影响）。根因与排查过程见 `docs/phase1-adapter-start.md`。

- 项目仓库：https://github.com/yeweimei/a690-wddm-kmd
- 当前骨架：`kmd/skeleton/`（WDDM 2.0、render-only、根枚举 `ROOT\A690KMD`、仍不碰硬件/原厂驱动）
- 下一步：最小 Device/Allocation/Context 流程验证，然后进入 GPU bring-up。

## 目录
- `PLAN.md` — 总体推进规划（阶段、里程碑、工作流、风险、验收）
- `docs/` — 调研报告、参考实现对比、构建环境、设备清单等
- `kmd/` — 自研 KMD 源码与构建脚本
- `umd/` — Mesa Turnip WDDM 后端（`tu_knl_wddm.cc`）等 UMD 侧改动
- `tests/` — 内核/用户态测试程序与验证脚本
- `tools/` — 构建、部署、备份、恢复、设备探测工具
- `device-dump/` — 从测试机采集的设备/驱动清单与备份（大文件不入 git）
- `refs/` — 参考项目笔记（注意许可证）

## 关键参考
- 可行性报告：`docs/C_KMD_FEASIBILITY.md`
- 参考 KMD：`SharkyWoA/Adreno740-KMD`（AGPL-3.0）、`sjkxciuciu/WOA-AT-ELISH`（GPL-3.0）、`MahanYTT/s23-windows-11`（MIT）
- Linux 参考：`drivers/gpu/drm/msm/adreno`（A690 自 6.5）、MateBook E Go Linux DTS/显示移植

## 安全约束
- 测试机为纯测试机、数据不重要（可随时重装）；KMD 安装/替换前保留最小可回退手段（原驱动 INF/安装包或重装路径）即可，不做大量备份。
- 先测试签名（testsigning + Secure Boot off 已满足），生产分发另走 EV + attestation。
- 参考代码许可证需先评估，禁止直接复制 AGPL/GPL 代码进非兼容许可证模块。
