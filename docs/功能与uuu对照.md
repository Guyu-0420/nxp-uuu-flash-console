# 功能与 uuu 对照

维护烧录行为时以本文为准。界面不直接拼命令。命令在 `src/uuu/UUUAdapter.cpp` 发出，参数在 `src/task/TaskManager.cpp` 决定。

`src/uuu/ScriptBuilder.cpp` 未接入界面，也未接入 `TaskManager`。改烧录命令不要改这个文件。

内置脚本（`sd_all`、`emmc_all`、`nvme_all`、`nand`、`qspi`、`spi_nand`、`fat_write`）在 uuu 程序内部。本仓库只传脚本名。脚本正文见 `uuu功能说明.md`。

## 1. 命令怎么拼

可执行文件 `UUUAdapter::resolveExecutable`，顺序：

1. 界面「UUU 路径」写入的 `config.ini`
2. 程序目录下的 `uuu` / `uuu.exe`
3. 环境变量 `UUU_PATH`
4. `/usr/bin/uuu`（非 Windows）
5. `PATH`

超时秒数来自 `config.ini` 的 timeout，默认 30。烧录同时传 `-t` 和 `-T`。检测、读回、重启、FAT 写入只在注明的命令里带 `-t`。

并行烧录：每台设备一个 `UUUAdapter`。烧录命令优先带 `-ms <序列号>`（设备重新枚举后 USB 路径会变、序列号不变），序列号不可用时退回 `-m <usbPath>`（`uuu -lsusb` 的 Path 列，例如 `1:2`）。

工作目录：有系统镜像时用镜像所在目录，否则用启动文件所在目录。

## 2. 烧录脚本选择

1. **自动选择（默认）**：插上板子，uuu自动读取chip，用本地芯片配置 `config/<chip>-config.cfg` 的 `[script]` 段。
2. **用户选择**：一个板子可能有多个墓表介质，config 里面会把芯片手册支持的都写出来，用户可在界面上选择。
3. **用户自定义脚本**：用户可以自己上传.lst文件

第 1、2 项传给 uuu 的是**脚本名**（`uuu -b sd_all`）；第 3 项传的是**文件路径**（`uuu -b D:/xxx.lst`）。


### 2.1 系统镜像

块设备（SD / eMMC / NVMe）烧整卡 wic，命令行带两个文件：Bootloader + 系统镜像。
NAND / QSPI NOR / SPI NAND 只烧 Bootloader，命令行只带Bootloader。

| 介质 | 传给 `-b` 的文件 |
| --- | --- |
| sd / emmc / nvme | Bootloader + 系统镜像 |
| nand / qspi / spi_nand | 只有 Bootloader |

## 3. 功能对照

### 3.1 检测设备

界面：「检测设备」，后台每 5 秒自动检测（烧录时不检测）。

```text
uuu -lsusb
```

解析在 `src/uuu/OutputParser.cpp`。`FB` 表示停在 Fastboot，不能开始烧录。

### 3.2 整卡烧录 / 启动文件烧录

界面：「开始整卡烧录」或「开始启动文件烧录」。一次提交烧所有可烧设备。已有任务时拒绝下一批。

```text
uuu [-ms <序列号>|-m <usbPath>] -t <秒> -T <秒> -b <脚本> <启动文件> [系统镜像]
```

代码：`MainWindow::startFlash` → `TaskManager::submit` → `startJob` → `UUUAdapter::start`。

阶段由 uuu 输出行决定，`OutputParser`：`SDP:` / `SDPS:` / `SDPV:` 加载启动文件，进入 `FB:` 之前为等待 Fastboot，`FB:` 且含 `flash` 为写镜像，`FB: done` 或 `Success 1 Failure 0` 为完成。

### 3.3 中断烧录

只作用于烧录进程，不作用于检测、读回、重启、FAT。

- Windows：`CTRL_BREAK_EVENT`，发不出则 `terminate`
- 其他系统：`SIGINT`
- 2 秒后进程仍在：`kill`

代码：`TaskManager::cancel` / `cancelAll` → `UUUAdapter::cancel`。

### 3.4 解压官方镜像包

`BspExtractor` 用系统 `unzip` 从官方 zip 抽出启动文件和系统镜像。版本不一致时界面禁止烧录。

### 3.5 读回校验 

仅 SD、eMMC。设备须在 Fastboot。程序每次写脚本到数据目录 `scripts/verify_<介质>.lst`。

```text
uuu -t <秒> -b <数据目录>/scripts/verify_sd.lst <系统镜像>
uuu -t <秒> -b <数据目录>/scripts/verify_emmc.lst <系统镜像>
```

`verify_sd.lst` 使用 `${sd_dev}`，`verify_emmc.lst` 使用 `${emmc_dev}`。正文：

```text
uuu_version 1.5.243
# @_image                | wic image to verify (read back and compare CRC32)
FB: ucmd setenv fastboot_dev mmc
FB: ucmd setenv mmcdev ${sd_dev}
FB: ucmd mmc dev ${sd_dev}
FB: crc -f _image -seek 0x800000 -skip 0x800000
FB: done
```

`-seek` / `-skip` 的 `0x800000` 是跳过前 8MB。原因：`sd_all` 写完整卡后又把启动文件写进前 8MB，这一段与 wic 原文件不一致。

代码：`TaskManager::verifyCrc` → `UUUAdapter::runUtility`。

### 3.6 重启设备

设备须在 Fastboot。这是 uuu 单条命令，不是 `-b` 脚本。

```text
uuu -t <秒> FB: reboot
```

代码：`TaskManager::resetDevice` → `UUUAdapter::runUtility`。参数是两个独立参数：`FB:` 和 `reboot`。

### 3.7 FAT 写入

仅 SD、eMMC，仅分区根目录。设备须在 Fastboot。

读分区表有两步。先由 `PartitionTable::parseImage` 解析所选 wic，不调用 uuu。设备在 Fastboot 时再执行：

```text
uuu -t <秒> -b <数据目录>/scripts/list_parts.lst
```

`list_parts.lst`：

```text
uuu_version 1.5.243
FB: ucmd mmc dev ${sd_dev}
FB: ucmd mmc part
FB: done
```

eMMC 把 `${sd_dev}` 换成 `${emmc_dev}`。代码：`TaskManager::listFatPartitions` → `UUUAdapter::listPartitions`。

写入：

```text
uuu -t <秒> -b fat_write <本地文件> mmc <设备:分区> <目标文件名>
```

`<设备:分区>` 来自 `FatPartition::writeArg`。从 wic 解析、设备号未知时，拼出来的字符串是 `${` + `fatDeviceVar()` + `}:分区号`。`fatDeviceVar()` 本身已是 `${sd_dev}` 或 `${emmc_dev}`，因此实际参数形如 `${${sd_dev}}:1`。板子 `mmc part` 回填了设备号时，参数改为 `<设备号>:<分区号>`。代码：`TaskManager::writeFatFile`。

### 3.8 启动介质与芯片

不单独调用 uuu。介质决定第 2 节的脚本名，以及是否追加系统镜像。芯片决定读哪个 `config/*-config.cfg`（`AppConfig::chipConfig`）。匹配规则：全名相等，或去掉数字边界后的后缀相等。`MX95` 可以匹配 `IMX95`，不能匹配 `MX952`。

### 3.9 并行烧录

同 3.2。`TaskManager::submit` 对每台可烧设备调用一次 `startJob`。每条命令的 `-m` 不同，脚本和文件相同。

### 3.10 本机 API

`src/api/FlashApiServer.cpp`，默认 `127.0.0.1:8765`（`config.ini` 的 `Api/Enabled`、`Api/Port`）。API 不另写 uuu 命令，转调上面的函数。

| 方法 | 路径 | 转到 |
| --- | --- | --- |
| GET | /v1/health | 存活与端口 |
| GET | /v1/devices | 最近一次检测结果 |
| GET | /v1/tasks | 任务记录 |
| GET | /v1/tasks/\<id\> | 单条任务 |
| POST | /v1/detect | `TaskManager::detect` |
| POST | /v1/flash | `TaskManager::submit` |
| POST | /v1/cancel | 显式 {"all":true} 取消全部，或按非空 taskId 取消一条；空请求返回 400 |

### 3.11 定制脚本（预设）

界面「定制脚本」页：预设 → 参数 → 生成脚本 → 直接烧录。预设只来自 presets/ 目录（数据目录 + 程序同目录）下的 `*.uuu` / `*.lst`，不列 uuu 内置脚本。

```text
uuu -t <秒> -T <秒> -b <数据目录>/scripts/<预设>.lst <按出现顺序的文件参数...>
```

代码：`MainWindow::flashPreset` → `TaskManager::flashScript` → `UUUAdapter::startScript`。**与整卡烧录同走 Flash 模式**：阶段解析、阶段超时、任务记录（`tasks.json` + `logs/<id>.log`）都生效。

文件参数不内联进脚本，保留裸占位符 `_flash.bin`，由 uuu 的 `-b` 位置参数按出现顺序替换。真机验证：uuu 不替换 `${_x}`，也不替换带引号的 `_x`；路径作为参数传入时含空格也安全。非文件参数（`@const` / `@enum` / `@mode`）内联进脚本。

`@mode` + `@if` 条件块在渲染时裁剪；只在 `@if` 分支里用到的参数随条件自动显隐。`@draft` 模板在预设下拉标注「需验证」、灰显不可烧录。解析与渲染在 `src/uuu/ScriptPreset.cpp`，表单在 `MainWindow::rebuildPresetParams`。

`POST /v1/flash` 正文：`bootloader`、`image`、`media`、`board`、`script`、`scriptPath`、`usbPath`。`usbPath` 为空时烧所有可烧设备。`script` 是内置脚本名，`scriptPath` 是 `.lst` 路径。

### 3.12 串口（uuu 无对应）

uuu 只管 USB 阶段，没有读串口的能力。板子停在串行下载后没重新枚举、或没进 Fastboot 时，uuu 的日志看不出原因；本程序直接读板子的 DEBUG UART（`src/serial/SerialConsole.cpp`，Qt Serial Port），既能看启动日志，也能发 U-Boot 命令（`mmc list` / `mmc info` / `env info` / `mmc erase`）。

端口与波特率记在 `config.ini` 的 `Serial/Port`、`Serial/Baud`（默认 115200），端口下拉里的默认调试口提示取自板型配置的 `b*.debugUart`（见 `NXP板卡资料.md`）。串口与 uuu 互不干扰：uuu 走 USB，串口走板子的 UART。
