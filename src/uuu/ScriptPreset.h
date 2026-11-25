#pragma once

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

// 定制脚本预设：把 presets/ 下的 uuu 脚本（*.uuu / *.lst）
// 里的元数据解析出来，界面按类型渲染，再把用户填的值回填进脚本，生成一份可直接
// `uuu -b <脚本>` 执行的脚本。
//
// 元数据（`# @...` 注释）：
//   `# @title <名称>`            → 下拉框显示名（缺省用首条普通注释或文件名）
//   `# @group <分组>`            → 下拉框分组标题（缺省归「其它」）
//   `# @名字 | 说明`             → 可选参数，界面让用户选文件 / 输入
//   `# @名字 [默认值] | 说明`     → 有默认值，界面灰显，不传参
//   `# @!名字 | 说明`            → 必填（界面必须让用户给值）
//   `# @file 名字 [默认值] | 说明` → 文件参数；无默认值 = 可选文件
//   `# @const 名字 [值] | 说明`    → 常量，界面灰显，值写进脚本
//   `# @enum 名字 [默认] | options: a, b, c | 说明`           → 下拉枚举
//   `# @mode 名字 [默认] | options: key:标签, key:标签 | 说明` → 下拉选择（值用 key）
//   `# @if 名字 == 值` / `# @endif`                            → 条件块，成立才保留块内命令
//   `# @draft`                                                  → 未验证模板，界面灰显、不可烧录
// 默认值若等于另一个参数名（如 `_filename [_image]`），取那个参数的值。
namespace ScriptPreset {

// 下拉项：value 写进脚本 / 用于 @if 比较，label 是界面显示文字。
struct Option {
    QString value;
    QString label;
};

// 参数类型。
enum class Kind {
    Generic,  // 旧式 `# @名字`：无默认值 = 可选文件；有默认值 = 固定
    File,     // `# @file`
    Const,    // `# @const`：固定值，界面灰显
    Enum,     // `# @enum`：下拉枚举
    Mode,     // `# @mode`：下拉选择（key:标签）
};

// 显示条件：`all` 里的 `(变量, 值)` 全部成立才算满足。
struct Condition {
    QVector<QPair<QString, QString>> all;
};

struct Param {
    QString name;         // `# @` 声明的名字
    QString description;  // `|` 后面的说明
    QString value;        // 固定 / 默认值（`[...]` 原样保留）
    QString ref;          // 默认值是另一个参数名时（如 `_filename [_image]`），记这里
    bool hasDefault = false;
    bool editable = true; // 无默认值 → true（用户填）
    bool required = false; // `# @!名字` 的 `!` = 必填
    Kind kind = Kind::Generic;
    QVector<Option> options;  // Enum / Mode 的候选项
    QVector<Condition> visibleWhen;  // 只在 `@if` 分支里出现时，值满足才显示
};

struct Preset {
    QString id;           // 预设名（内置脚本名，或文件名去扩展名）
    QString title;        // 显示名（`# @title`，或首行非 `#@` 注释；缺省 = id）
    QString group;        // 下拉框分组（`# @group`；缺省 = 空，界面归「其它」）
    QString scriptText;   // 脚本全文
    QVector<Param> params;
    bool draft = false;   // `# @draft`：未真机验证模板，界面灰显
};

// 下拉类型（Enum / Mode）：界面用 QComboBox 渲染。
bool isChoice(const Param& param);

// 是否文件路径参数：值走 `-b` 位置参数，脚本里保留裸占位符。
bool isFilePath(const Param& param);

// 文件名像不像整卡镜像（.wic / .img）：用于烧录前识别「引导镜像 / 整卡镜像」填反。
bool looksLikeWholeCardImage(const QString& path);

// 文件名像不像引导镜像（imx-boot / *-flash_evk 等）：同上。
bool looksLikeBootloader(const QString& path);

// 参数当前是否应显示（visibleWhen 为空恒显示；否则任一条件满足即显示）。
bool visible(const Param& param, const QMap<QString, QString>& values);

// 解析脚本全文里的 `# @...` 元数据行。
QVector<Param> parseParams(const QString& scriptText);

// 解析一个预设（id = 显示名）。
Preset parsePreset(const QString& id, const QString& scriptText);

// 目录下所有 *.uuu / *.lst，按名字排序。
QVector<Preset> loadDir(const QString& dir);

// 用 values 替换脚本里的参数名（含 `${名字}`），剔除 `# @` 元数据行，
// 并按 `@if` / `@endif` 条件裁剪命令，生成可执行脚本全文。
// inlineFiles = true 时文件参数也换成带引号的真实路径（导出可直接跑的脚本）。
QString render(const Preset& preset, const QMap<QString, QString>& values,
               bool inlineFiles = false);

// 文件路径参数的值（按渲染后脚本里出现的顺序），传给 `uuu -b <脚本> <参数...>`。
QStringList fileArguments(const Preset& preset, const QMap<QString, QString>& values);

// 界面用：一行「参数名  [默认值]  说明」。
QString paramSummary(const Param& param);

} // namespace ScriptPreset
