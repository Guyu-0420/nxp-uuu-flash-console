# 产品需求文档（PRD）：NXP UUU Flash Console 动态脚本生成与单板烧录模块

> **修订说明（2026-11-20）**：本版基于原始 PRD 修订。原稿三处技术方案与真机实测结论冲突（命令拼法、空格路径、进程层归属），已修正；
> 修正处标 **〔F1〕〔F2〕〔F3〕** 并给出依据。产品需求（预设模板清单、参数交互、状态提示）全部保留。
> 依据文档：`uuu脚本真机验证记录.md`（真机实测）、`功能与uuu对照.md`（架构红线）、`uuu功能说明.md`（uuu 语法）。

## 1. 项目背景与运行环境
- **项目名称**：NXP UUU Flash Console（现有 Qt/C++ 桌面应用增量开发）
- **技术栈**：C++17 / Qt Widgets（UI 由 `MainWindow::buildUi()` 代码构建，**项目无 `.ui` 文件**）
- **运行平台**：Windows 11（64 位），暂不考虑 Linux 兼容
- **外部依赖**：`uuu.exe` 随程序打包，路径解析走现有 `UUUAdapter::resolveExecutable()` 五级回退（界面 UUU 路径 → exe 同目录 → `UUU_PATH` 环境变量 → `/usr/bin/uuu` → `PATH`）。
  **〔修正〕** 原稿 `applicationDirPath()/tools/uuu.exe` 单一路径与现状不符；如需 `tools/` 子目录，在 resolveExecutable 里加一级候选即可，不改整体顺序。

## 2. 核心业务目标（保留原稿）
面向不熟悉编译与 UUU 语法的终端用户，提供**可视化参数配置 → 实时生成可独立运行的脚本 → 单板一键烧录与日志状态监控**的完整闭环。

**与现有能力的关系**：项目已实现「定制脚本」tab（`ScriptPreset` 解析 `# @` 参数、预览、`flashScript` 执行），本 PRD 是其**增量扩展**：新增参数控件类型（const/enum）、预设模板库、状态提示文案、手动编辑预览。

## 3. 功能需求详细规格

### 3.1 脚本元数据指令协议（兼容现有 `# @` 语法）

**〔F2 前置约束（真机实测）〕** 脚本正文内联的文件路径**不能含空格**（`>` 前缀、加引号均无效，四组 `-dry` 对照验证）。
因此参数值分两类处理：
- **文件路径值**：保留 `_参数名` 占位符在脚本里，**通过 `-b` 命令行参数按声明顺序传入**（uuu 对参数自动加引号，含空格安全——11/11 成功烧录即此路径）；
- **非路径值**（枚举名、设备号、变量名等）：直接内联渲染进脚本（无空格问题）。

在保留 NXP UUU 原生注释参数语法（`# @_var [default] | desc`）的基础上，扩展类型与选项指令，驱动左侧「参数」面板动态生成控件：

1. **文件选择型**（无类型段，默认类型；无默认值时弹「选择…」，有默认值时可改）：
   ```
   # @_flash.bin | 引导镜像文件 (imx-boot / flash.bin)
   ```
   渲染为：`QLineEdit`（可输入）+ `QPushButton("选择…")`。

2. **锁定常数量**（`kind: const`，默认灰显只读，勾选「解锁修改」后可编辑）：
   ```
   # @_mmc_dev [0] | kind: const | MMC 控制器总线号 (eMMC=0, SD=1)
   ```
   渲染为灰显只读 + 右侧「解锁」复选框。解锁后按普通输入处理（内联渲染，非路径值）。

3. **下拉枚举型**（`kind: enum`，用于板型、DTB 列表、存储介质）：
   ```
   # @_dtb_name [imx95-19x19-evk.dtb] | kind: enum | options: imx95-19x19-evk.dtb, imx95-19x19-evk-adv7535.dtb, imx95-19x19-evk-boe-wxga-lvds-panel.dtb | 选择设备树 (DTB)
   ```
   渲染为 `QComboBox`，默认选中 `[默认值]`。
   **〔语法修正〕** 原稿 `options:` 嵌在第一个 `|` 后的描述段、与 desc 共用分隔符有歧义；改为 `options:` 独立段（枚举项逗号分隔，不允许含逗号/竖线）。

4. **DTB 生效方式（env / flash）——〔方案修正〕不做 `kind: mode` 条件分支指令**：
   条件显隐 + 脚本内容分支本质是在注释里写模板 DSL，复杂度跳跃大、真机验证面翻倍。需求等价表达：
   - **预设 A「DTB 配置 - 方式A（改环境变量）」**：
     ```
     FB: ucmd setenv fdtfile ${_dtb_name}
     FB: ucmd saveenv
     ```
   - **预设 B「DTB 配置 - 方式B（写入外部 DTB 文件）」**：
     ```
     FB: ucmd setenv fastboot_buffer ${loadaddr}
     FB: download -f _custom_dtb
     FB: ucmd if test ! -n "$fastboot_bytes"; then setenv fastboot_bytes $filesize; else true; fi
     FB: ucmd fatwrite mmc ${_mmc_dev}:1 ${fastboot_buffer} ${_dtb_name} ${fastboot_bytes}
     ```
   两个预设参数基本相同，用户按需求选其一。若后续实测确认多脚本复用同一组参数且分支频繁，再立项 `kind: mode`（二期）。

5. **必填标记**（现有实现已支持）：
   ```
   # @!_image | 必填：要烧的镜像
   ```
   界面显示 `*`，未填拦截（真机验证 uuu 自身不校验 `!`，由界面把关）。

**解析器落点**：扩展 `ScriptPreset::parseParams` 正则与 `Param` 结构（新增 `kind`、`options` 字段），保持 `# @_名字` 在前（uuu 原生要求），类型段全部放 `|` 之后的描述区。**不允许**原稿 `# @file _flash.bin` 这种"类型在前、名字在后"写法——现有正则会把 `file` 解析成参数名。

### 3.2 内置预设模板库（Presets）

在 `presets/` 目录（现有位置，程序同目录 + 数据目录双扫描）内置标准化 `.uuu` 模板，启动与「刷新」时自动加载到「预设」下拉框：

**① 芯片全量烧录模板**：
- `i.MX95 - eMMC 整卡烧录 (含 DTB 配置)`
- `i.MX95 - SD 卡整卡烧录 (含 DTB 配置)`
- `i.MX95 - FlexSPI NOR 引导烧录`
- `i.MX93 - eMMC 整卡烧录 (含 DTB 配置)`
- `i.MX93 - SD 卡整卡烧录 (含 DTB 配置)`
- `i.MX8MQ / i.MX8MM - eMMC 整卡烧录`

**② 特殊单分区更新模板**：
- `单分区更新 - 仅更新 Bootloader`
- `单分区更新 - 仅更新内核与设备树 (Image + DTB 写入 FAT 分区)`
- `单分区更新 - 仅更新根文件系统 (rootfs 分区)` —— **〔风险标注〕依赖板端 u-boot fastboot 按 GPT 分区名写入的能力，NXP 默认 u-boot 只确认开放 `all`/`bootloader` 两个标识，分区名写入未真机验证。模板先写好，标注「需验证」，验证通过前界面灰显**
- `单分区更新 - 恢复出厂环境变量 (env erase)`

**模板正文约束（保留原稿并注明依据）**：
- i.MX95 / i.MX93 模板必须包含 `SDPS: boot -scanterm -f ... -scanlimited 0x800000` 及 `SDPV: write -skipspl`、`SDPV: jump`（取自 `uuu -bshow sd_all/emmc_all` 真实输出）；
- i.MX8MQ/8MM 兼容 `SDP:` 指令（同来源）；
- **首行必须是 `uuu_version <版本>`**（真机验证：否则 uuu 不认脚本、会把文件当 bootloader 下载）；
- 模板正文**不含任何本机文件路径**（路径全部走 3.1 的参数机制）。

### 3.3 右侧「脚本预览」与实时渲染引擎

1. **实时渲染**：左侧「参数」面板任意控件值变化时，模板引擎即时（现有实现已满足，`textChanged` 直连）将非路径值内联、路径值保留占位符，刷新右侧 `QPlainTextEdit`（UUU 语法高亮为可选增强，行号现有控件已自带）。
2. **命令行预览同步**：预览框底部标签实时显示即将执行的完整命令：
   ```
   uuu -t 30 -b "C:\...\scripts\<预设名>.uuu" "<arg0>" "<arg1>" ...
   ```
   **〔F1 修正〕** 原稿 `uuu.exe -t 30 "<脚本文件>"`（位置参数）**错误**：`uuu <文件>` 会把该文件**当作 bootloader 下载进板子**（真机实测崩板两次）。脚本必须走 `-b`，参数按脚本 `# @` 声明顺序跟在后面。
3. **手动微调与导出**（保留原稿）：
   - 允许在右侧预览区手动修改生成后的脚本（标题旁显示 `*已手动编辑`；再次改左侧表单时弹窗确认是否覆盖手动修改）；
   - **〔约束〕** 手动编辑仅限**非路径行**的改动；若改动涉及 `_参数名` 占位符，命令行参数列表同步失效时需在预览底部提示（避免脚本与参数错位烧错文件）；
   - 「保存脚本…」：`QFileDialog::getSaveFileName` 导出独立 `.uuu` 文件（现有 `savePresetScript` 已实现）。**给客户独立运行时**，文件路径占位符需在导出前替换为相对路径说明或要求客户自行替换——导出时弹窗说明。

### 3.4 「用生成的脚本烧录」单板执行与状态机

**〔F3 修正〕** 不新建 `UuuProcessRunner`。项目红线（`功能与uuu对照.md`）：*界面不直接拼命令，命令在 `UUUAdapter.cpp` 发出，参数在 `TaskManager.cpp` 决定，GUI 不读进程输出*。本需求全部落在现有管道上：

1. **前置校验**（现有 `flashPreset` 已做，增强）：
   - 必填/文件参数已选且 `QFileInfo::exists()`；缺失弹窗高亮对应参数项并中止；
   - **〔新增〕** 文件路径值含空格时提示用户移到无空格目录，或直接放行（参数传递安全）——放行，仅日志记一条；
   - 最终脚本（含手动编辑内容）写入 `scripts/<预设名>.uuu`（UTF-8，现有行为）。
2. **子进程调度**（现有 `TaskManager::flashScript` → `UUUAdapter::runUtility`，增强点）：
   - 烧录中禁用「用生成的脚本烧录」按钮（现有 `updateUi` 机制）；
   - **〔修正〕** `runUtility` 当前走 Utility 模式（无阶段解析）。定制脚本烧录应与整卡烧录同等对待：**复用 Flash 模式**（`OutputParser::parseLine` 阶段解析 + 阶段超时 + 任务记录 + 日志落盘），即扩展 `UUUAdapter::start` 接受"脚本+参数列表"替代"内置脚本名"。这是本 PRD 在 Adapter 层唯一的实质改动。
3. **顶部状态栏联动解析**（现有 `stageChanged` 信号 + `OutputParser` 证据判定，只改文案映射）：
   - `Wait for Known USB Device Appear` / `WaitDevice` → 黄色：`等待设备接入：请确认拨码置于串行下载模式，USB 接入下载口并上电`
   - `SDPS:` / `SDP:` → `LoadBootloader` 蓝色：`阶段 1/3：正在通过 BootROM 加载 Bootloader…`
   - `SDPV:` → 仍属 `LoadBootloader`（SPL 接棒段），文案：`阶段 2/3：正在加载 SPL 与 U-Boot 并跳转…`（**注**：SDPV 由现有 parser 归入 LoadBootloader，如需三段细分，在 `TaskStage` 加 `LoadSPL` 态并同步 `stageStartPercent`，属小改）
   - `FB:` 且含 `flash` → `FlashImage` 蓝色：`阶段 3/3：已进入 Fastboot，正在写入分区与配置…`
   - **〔修正〕** 成功判定不采用原稿 `exitCode==0 且含 Done`（弱判据）：沿用现有证据判定——`FB: done` 或 `Success N Failure 0`（N≥1）且无失败证据、无权限证据、非超时。
   - 成功 → 绿色：`烧录完成！请断电并将拨码切换回目标启动介质`
   - 失败/超时 → 红色：`烧录失败（<错误分类>），请查看底部日志排查`（错误分类走现有 `FlashError` 12 类）
4. **任务记录（保留现有，原稿遗漏）**：每次定制脚本烧录写入 `tasks.json` + `logs/<id>.log`（可追溯 / SLA / 审计依赖此项，不得省略）。

## 4. 代码架构落点（增量修改，非平行新建）

原稿第 4 节三个新模块（`ScriptTemplateParser` / `DynamicParamFormBuilder` / `UuuProcessRunner`）与现有模块平行重复，**撤销**。落点如下：

| 能力 | 落点（现有文件） | 改动性质 |
|---|---|---|
| 参数类型解析（const/enum/`!`） | `src/uuu/ScriptPreset.{h,cpp}` | `Param` 加 `kind`/`options` 字段，正则扩展（`!` 必填已实现） |
| 动态参数表单（控件类型/显隐/解锁） | `src/gui/MainWindow.cpp` `rebuildPresetParams()` | 按 `kind` 分支生成控件 |
| 渲染（内联非路径值/保留路径占位符） | `src/uuu/ScriptPreset.cpp` `render()` | 现有词边界替换 + 文件值保留 |
| 命令行拼装（`-b <脚本> <args...>`） | `src/task/TaskManager.cpp` `flashScript()` | 参数列表按声明顺序传入 |
| 进程 + 阶段解析 + 超时 | `src/uuu/UUUAdapter.{h,cpp}` `start()` 扩展 | 接受"脚本路径+参数"重载，走 Flash 模式 |
| 状态栏文案 / 三段进度 | `src/gui/MainWindow.cpp` `updateStages()` | 文案映射，阶段细分可选 |
| 预设模板库 | `presets/*.uuu` 数据文件 | 纯内容，零代码 |
| 单元测试 | `tests/ScriptPresetTest.cpp` | 扩参数类型用例；`OutputParser` 用例不动 |

## 5. 验收标准

1. 选预设 → 填/选参数 → 右侧实时预览正确（文件值保留占位符、非路径值内联）；
2. 命令行预览 = `uuu -t <秒> -b <脚本> <按序参数...>`，且真机 `-dry` 通过；
3. 含空格路径（如 `OneDrive - NXP/...`）的**文件参数**可正常烧录（参数传递路径）；
4. 必填参数未填 → 拦截并高亮；const 锁定项灰显、解锁后可编辑；enum 项下拉默认选中默认值；
5. 烧录全程顶部状态按 3.4 文案流转；失败给出错误分类；
6. 每次烧录在 `tasks.json` 与 `logs/` 留记录；
7. 手动编辑后提示 `*已手动编辑`，再改表单弹覆盖确认；
8. 导出 `.uuu` 可独立发给客户（附占位符说明）；
9. `presets/` 内 ① 类模板全部真机烧录通过；② 类「rootfs 分区」模板验证通过前保持灰显；
10. 全量测试（ctest）通过，`功能与uuu对照.md` 同步更新。