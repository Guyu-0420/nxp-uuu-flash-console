#pragma once

#include <QMap>
#include <QString>
#include <QStringList>
#include <QVector>

// 定制脚本预设：把 uuu 脚本（内置脚本 `uuu -bshow <name>`，或 presets/ 下的 *.uuu / *.lst）
// 里的 `# @名字 [默认值] | 说明` 位置参数解析出来，界面按「可选 / 不可选」渲染，
// 再把用户填的值回填进脚本，生成一份可直接 `uuu -b <脚本>` 执行的脚本。
//
// 规则（取自 uuu 脚本语法，1.5.243）：
//   `# @名字 | 说明`          → 无默认值 = 可选，用户选文件 / 输入
//   `# @名字 [默认值] | 说明`  → 有默认值 = 不可选，界面灰显默认值
//   默认值若等于另一个参数名（如 `_filename [_image]`），取那个参数的值。
//   `# @!名字` 的 `!` 表示必填，仍按可选处理（要求用户给值）。
namespace ScriptPreset {

struct Param {
    QString name;         // `# @` 声明的名字
    QString description;  // `|` 后面的说明
    QString value;        // 固定参数的默认值（`[_flash.bin]` 原样保留）；可选参数为空
    QString ref;          // 默认值是另一个参数名时（如 `_filename [_image]`），记这里
    bool hasDefault = false;
    bool editable = true; // 无默认值 → true（用户填）
};

struct Preset {
    QString id;           // 预设名（内置脚本名，或文件名去扩展名）
    QString title;        // 显示名（首行非 `#@` 注释；缺省 = id）
    QString scriptText;   // 脚本全文
    QVector<Param> params;
};

// 解析脚本全文里的 `# @名字 [默认值] | 说明` 行。
QVector<Param> parseParams(const QString& scriptText);

// 解析一个预设（id = 显示名）。
Preset parsePreset(const QString& id, const QString& scriptText);

// 目录下所有 *.uuu / *.lst，按名字排序。
QVector<Preset> loadDir(const QString& dir);

// 用 values 替换脚本里的参数名（按词边界，跳过 `# @` 声明行），生成可执行脚本全文。
QString render(const Preset& preset, const QMap<QString, QString>& values);

// 界面用：一行「参数名  [默认值]  说明」。
QString paramSummary(const Param& param);

} // namespace ScriptPreset
