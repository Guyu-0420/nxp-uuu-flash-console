#include "uuu/ScriptPreset.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPair>
#include <QRegularExpression>
#include <QSet>

namespace ScriptPreset {

namespace {

// 参数名允许字母数字、下划线、点、减号、加号（如 imx93-11x11-evk-flexspi-nand-m2.dtb）。
const QString kNamePattern = QStringLiteral("[A-Za-z0-9_.+-]+");

// 整行 `# @[!]关键字 其余`：captured(1) = `!`，captured(2) = 关键字，captured(3) = 其余。
const QRegularExpression& directiveRe()
{
    static const QRegularExpression re(QStringLiteral("^\\s*#\\s*@(!?)(") + kNamePattern
                                      + QStringLiteral(")(.*)$"));
    return re;
}

// `# @title <名称>`。
const QRegularExpression& titleRe()
{
    static const QRegularExpression re(QStringLiteral("^\\s*#\\s*@\\s*title\\s+(.*)$"));
    return re;
}

// `# @if 名字 == 值`。
const QRegularExpression& condRe()
{
    static const QRegularExpression re(QStringLiteral("^\\s*#\\s*@\\s*if\\s+(")
                                      + kNamePattern + QStringLiteral(")\\s*==\\s*(.+?)\\s*$"));
    return re;
}

// `# @endif`。
const QRegularExpression& endifRe()
{
    static const QRegularExpression re(QStringLiteral("^\\s*#\\s*@\\s*endif\\b"));
    return re;
}

// `名字 [默认值] | 说明`（file/const/enum/mode 的公共部分）。
const QRegularExpression& declRe()
{
    static const QRegularExpression re(QStringLiteral("^\\s*(") + kNamePattern
                                      + QStringLiteral(")\\s*(?:\\[([^\\]]*)\\])?\\s*(?:\\|\\s*(.*))?$"));
    return re;
}

// 旧式 `[默认值] | 说明`。
const QRegularExpression& legacyTailRe()
{
    static const QRegularExpression re(QStringLiteral(
        "^\\s*(?:\\[([^\\]]*)\\])?\\s*(?:\\|\\s*(.*))?$"));
    return re;
}

// 行内参数名：`${名字}` 或独立的名字（前后不是参数名字符）。
const QRegularExpression& tokenRe()
{
    static const QRegularExpression re(QStringLiteral("\\$\\{(") + kNamePattern
        + QStringLiteral(")\\}|(?<![\\w.+{-])(") + kNamePattern
        + QStringLiteral(")(?![\\w.+-])"));
    return re;
}

bool isKindKeyword(const QString& kw)
{
    return kw == QLatin1String("file") || kw == QLatin1String("const")
        || kw == QLatin1String("enum") || kw == QLatin1String("mode");
}

// 默认值是不是另一个参数名（如 `_filename [_image]`）。
QString resolveRef(const QVector<Param>& params, const QString& def)
{
    for (const Param& p : params) {
        if (p.name == def)
            return p.name;
    }
    return QString();
}

// 单个参数的实际取值：常量取固定值；下拉取用户选的值；固定参数取默认值；
// 默认值是参数名时取那个参数的值；否则取用户值。
QString effectiveValue(const Param& param, const QMap<QString, QString>& values)
{
    if (param.kind == Kind::Const)
        return values.value(param.name).isEmpty() ? param.value : values.value(param.name);
    if (isChoice(param)) {
        const QString v = values.value(param.name);
        return v.isEmpty() ? param.value : v;
    }
    if (!param.hasDefault)
        return values.value(param.name, QString());
    if (!param.ref.isEmpty())
        return values.value(param.ref, param.value);
    return param.value;
}

// 把一行里的参数名替换成实际值；`${名字}` 整体替换，找不到值则原样保留。
// 文件路径参数：去掉 `${}` 与包裹的引号，只留裸占位符，由 uuu 的 `-b` 位置参数替换（真机验证：uuu 不替换 `${_x}`，也不替换带引号的 `_x`）。
QString substitute(const QString& line, const QMap<QString, QString>& effective,
                    const QSet<QString>& fileNames, const QSet<QString>& inlineFiles)
{
    QString out;
    int last = 0;
    QRegularExpressionMatchIterator it = tokenRe().globalMatch(line);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QString name = m.captured(1).isEmpty() ? m.captured(2) : m.captured(1);
        if (fileNames.contains(name) || inlineFiles.contains(name)) {
            int start = m.capturedStart();
            int end = m.capturedEnd();
            if (start > last && line.at(start - 1) == QLatin1Char('"'))
                --start;
            if (end < line.size() && line.at(end) == QLatin1Char('"'))
                ++end;
            out += line.mid(last, start - last);
            const QString value = effective.value(name);
            // 模板模式：保留裸占位符；内联模式：换成带引号的真实路径。
            if (inlineFiles.contains(name))
                out += value.isEmpty() ? name : QStringLiteral("\"%1\"").arg(value);
            else
                out += name;
            last = end;
            continue;
        }
        out += line.mid(last, m.capturedStart() - last);
        const QString value = effective.value(name);
        out += value.isEmpty() ? m.captured(0) : value;
        last = m.capturedEnd();
    }
    out += line.mid(last);
    return out;
}

// 解析 `options: a, b, c | 说明`：拆出选项列表与说明。
void parseOptions(const QString& tail, Kind kind, QString& description, QVector<Option>& options)
{
    QString desc = tail;
    QString optionsStr;
    const QString prefix = QStringLiteral("options:");
    if (tail.startsWith(prefix)) {
        const QString rest = tail.mid(prefix.size()).trimmed();
        const int bar = rest.indexOf(QLatin1Char('|'));
        if (bar >= 0) {
            optionsStr = rest.left(bar).trimmed();
            desc = rest.mid(bar + 1).trimmed();
        } else {
            optionsStr = rest;
            desc.clear();
        }
    }
    const QStringList items = optionsStr.split(QLatin1Char(','));
    for (const QString& raw : items) {
        const QString opt = raw.trimmed();
        if (opt.isEmpty())
            continue;
        Option o;
        if (kind == Kind::Mode || kind == Kind::Enum) {
            // `值:标签`：值写进脚本，界面显示标签（如 DTB 名 + 中文说明）。
            const int colon = opt.indexOf(QLatin1Char(':'));
            if (colon >= 0) {
                o.value = opt.left(colon).trimmed();
                o.label = opt.mid(colon + 1).trimmed();
            } else {
                o.value = opt;
                o.label = opt;
            }
        } else {
            o.value = opt;
            o.label = opt;
        }
        if (!o.value.isEmpty())
            options.push_back(o);
    }
    description = desc;
}

// PRD 语法：类型段写在第一个 `|` 之后（`| kind: const |`、`| kind: enum | options: a, b |`），
// 拆出 kind / options / 说明；类型在前的写法走上面的分支。
void parseTailSegments(const QString& tail, Param& p)
{
    const QStringList segments = tail.split(QLatin1Char('|'));
    QStringList descParts;
    for (const QString& raw : segments) {
        const QString seg = raw.trimmed();
        if (seg.startsWith(QLatin1String("kind:"))) {
            const QString k = seg.mid(QStringLiteral("kind:").size()).trimmed();
            if (k == QLatin1String("const"))
                p.kind = Kind::Const;
            else if (k == QLatin1String("enum"))
                p.kind = Kind::Enum;
            else if (k == QLatin1String("file"))
                p.kind = Kind::File;
        } else if (seg.startsWith(QLatin1String("options:"))) {
            const QString opts = seg.mid(QStringLiteral("options:").size()).trimmed();
            for (const QString& raw2 : opts.split(QLatin1Char(','))) {
                const QString opt = raw2.trimmed();
                if (opt.isEmpty())
                    continue;
                Option o;
                o.value = opt;
                o.label = opt;
                p.options.push_back(o);
            }
        } else if (!seg.isEmpty()) {
            descParts << seg;
        }
    }
    p.description = descParts.join(QStringLiteral(" | "));
}

} // namespace

bool isChoice(const Param& param)
{
    return param.kind == Kind::Enum || param.kind == Kind::Mode;
}

bool isFilePath(const Param& param)
{
    if (param.kind == Kind::File)
        return true;
    // 旧式 `# @名字`（无类型）：无默认值的可填参数按文件处理（与 ScriptBuilder 一致）。
    return param.kind == Kind::Generic && param.editable;
}

bool looksLikeWholeCardImage(const QString& path)
{
    const QString name = QFileInfo(path).fileName().toLower();
    return name.contains(QStringLiteral(".wic")) || name.contains(QStringLiteral(".img"));
}

bool looksLikeBootloader(const QString& path)
{
    const QString name = QFileInfo(path).fileName().toLower();
    return name.contains(QStringLiteral("imx-boot"))
        || name.contains(QStringLiteral("-flash_"))
        || name.contains(QStringLiteral("_flash_"));
}

bool visible(const Param& param, const QMap<QString, QString>& values)
{
    if (param.visibleWhen.isEmpty())
        return true;
    for (const Condition& c : param.visibleWhen) {
        bool ok = true;
        for (const QPair<QString, QString>& kv : c.all) {
            if (values.value(kv.first) != kv.second)
                ok = false;
        }
        if (ok)
            return true;
    }
    return false;
}

QVector<Param> parseParams(const QString& scriptText)
{
    QVector<Param> params;
    const QStringList lines = scriptText.split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        const QRegularExpressionMatch m = directiveRe().match(line);
        if (!m.hasMatch())
            continue;
        const QString bang = m.captured(1);
        const QString token = m.captured(2);
        const QString rest = m.captured(3);
        if (token.isEmpty())
            continue;
        // `@title` / `@if` / `@endif` 是控制指令，不是参数。
        if (token == QLatin1String("title") || token == QLatin1String("if")
            || token == QLatin1String("endif") || token == QLatin1String("draft"))
            continue;

        Param p;
        p.required = bang == QLatin1String("!");

        if (isKindKeyword(token)) {
            const QRegularExpressionMatch dm = declRe().match(rest);
            if (!dm.hasMatch())
                continue;
            p.name = dm.captured(1);
            p.hasDefault = dm.hasCaptured(2);
            p.value = p.hasDefault ? dm.captured(2).trimmed() : QString();
            const QString tail = dm.captured(3).trimmed();
            if (token == QLatin1String("file"))
                p.kind = Kind::File;
            else if (token == QLatin1String("const"))
                p.kind = Kind::Const;
            else if (token == QLatin1String("enum"))
                p.kind = Kind::Enum;
            else
                p.kind = Kind::Mode;
            if (isChoice(p))
                parseOptions(tail, p.kind, p.description, p.options);
            else
                p.description = tail;
            // 常量与带默认值的文件固定；下拉一律可编辑（让用户选）。
            if (p.kind == Kind::Const)
                p.editable = false;
            else if (p.kind == Kind::File)
                p.editable = !p.hasDefault;
            else
                p.editable = true;
            params.push_back(p);
            continue;
        }

        // 旧式 `# @名字 [默认值] | 说明`；PRD 语法把类型段写在 `|` 之后。
        const QRegularExpressionMatch lm = legacyTailRe().match(rest);
        if (!lm.hasMatch())
            continue;
        p.name = token;
        p.kind = Kind::Generic;
        p.hasDefault = lm.hasCaptured(1);
        p.value = p.hasDefault ? lm.captured(1).trimmed() : QString();
        parseTailSegments(lm.captured(2), p);
        if (p.kind == Kind::Const)
            p.editable = false;
        else if (isChoice(p))
            p.editable = true;
        else
            p.editable = p.required || !p.hasDefault;
        params.push_back(p);
    }
    // 有默认值且默认值是另一个参数名时，记下引用（渲染时再取那个参数的值）。
    for (Param& p : params) {
        if (p.hasDefault && !p.value.isEmpty())
            p.ref = resolveRef(params, p.value);
    }
    // 关联显隐：只在 `# @if` 分支里出现的参数，记下它的条件（值满足才显示）。
    QMap<QString, bool> seenOutside;
    QMap<QString, QVector<Condition>> gates;
    for (const Param& p : params) {
        seenOutside.insert(p.name, false);
        gates.insert(p.name, QVector<Condition>());
    }
    QVector<QPair<QString, QString>> condStack;
    for (const QString& line : lines) {
        const QString trimmed = line.trimmed();
        const QRegularExpressionMatch cond = condRe().match(trimmed);
        if (cond.hasMatch()) {
            condStack.push_back(qMakePair(cond.captured(1), cond.captured(2).trimmed()));
            continue;
        }
        if (endifRe().match(trimmed).hasMatch()) {
            if (!condStack.isEmpty())
                condStack.pop_back();
            continue;
        }
        if (trimmed.startsWith(QLatin1String("# @")))
            continue;
        QRegularExpressionMatchIterator it = tokenRe().globalMatch(line);
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            const QString name = m.captured(1).isEmpty() ? m.captured(2) : m.captured(1);
            if (!seenOutside.contains(name))
                continue;
            if (condStack.isEmpty()) {
                seenOutside[name] = true;
            } else {
                Condition c;
                c.all = condStack;
                gates[name].push_back(c);
            }
        }
    }
    for (Param& p : params) {
        if (!seenOutside.value(p.name) && !gates.value(p.name).isEmpty())
            p.visibleWhen = gates.value(p.name);
    }
    return params;
}

Preset parsePreset(const QString& id, const QString& scriptText)
{
    Preset preset;
    preset.id = id;
    preset.scriptText = scriptText;
    preset.params = parseParams(scriptText);
    const QStringList lines = scriptText.split(QLatin1Char('\n'));
    // 优先 `# @title`。
    for (const QString& line : lines) {
        const QRegularExpressionMatch m = titleRe().match(line);
        if (m.hasMatch()) {
            const QString text = m.captured(1).trimmed();
            if (!text.isEmpty()) {
                preset.title = text;
                break;
            }
        }
    }
    // 回退：首条非 `#@` 注释。
    if (preset.title.isEmpty()) {
        for (const QString& line : lines) {
            const QString trimmed = line.trimmed();
            if (trimmed.isEmpty())
                continue;
            if (trimmed.startsWith(QLatin1Char('#'))) {
                const QString text = trimmed.mid(1).trimmed();
                if (!text.isEmpty() && !text.startsWith(QLatin1Char('@'))) {
                    preset.title = text;
                    break;
                }
                continue;
            }
            break;
        }
    }
    if (preset.title.isEmpty())
        preset.title = id;
    // `# @group`：下拉框分组标题。
    static const QRegularExpression groupRe(QStringLiteral("^\\s*#\\s*@\\s*group\\s+(.+)$"));
    for (const QString& line : lines) {
        const QRegularExpressionMatch m = groupRe.match(line);
        if (m.hasMatch()) {
            preset.group = m.captured(1).trimmed();
            break;
        }
    }
    // `# @draft`：未真机验证模板，界面灰显、不可烧录。
    static const QRegularExpression draftRe(QStringLiteral("^\\s*#\\s*@\\s*draft\\b"));
    for (const QString& line : lines) {
        if (draftRe.match(line).hasMatch()) {
            preset.draft = true;
            break;
        }
    }
    return preset;
}

QVector<Preset> loadDir(const QString& dir)
{
    QVector<Preset> presets;
    const QDir base(dir);
    const QStringList filters = {QStringLiteral("*.uuu"), QStringLiteral("*.lst")};
    const QFileInfoList files = base.entryInfoList(filters, QDir::Files, QDir::Name);
    for (const QFileInfo& info : files) {
        QFile file(info.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        const QString text = QString::fromUtf8(file.readAll());
        presets.push_back(parsePreset(info.completeBaseName(), text));
    }
    return presets;
}

QString render(const Preset& preset, const QMap<QString, QString>& values,
                bool inlineFiles)
{
    QMap<QString, QString> effective;
    QSet<QString> fileNames;       // 模板：文件参数留裸占位符
    QSet<QString> inlineFileNames;  // 内联：文件参数换真实路径
    for (const Param& p : preset.params) {
        effective.insert(p.name, effectiveValue(p, values));
        if (!isFilePath(p))
            continue;
        if (inlineFiles)
            inlineFileNames.insert(p.name);
        else
            fileNames.insert(p.name);
    }

    QStringList out;
    const QStringList lines = preset.scriptText.split(QLatin1Char('\n'));
    QVector<bool> condStack;  // 外层条件是否成立
    for (const QString& line : lines) {
        const QString trimmed = line.trimmed();
        // `# @if 名字 == 值`：压入条件，指令本身不输出。
        const QRegularExpressionMatch cond = condRe().match(trimmed);
        if (cond.hasMatch()) {
            bool active = true;
            for (bool c : condStack) {
                if (!c)
                    active = false;
            }
            condStack.push_back(active
                && effective.value(cond.captured(1)) == cond.captured(2).trimmed());
            continue;
        }
        // `# @endif`：弹出一个条件。
        if (endifRe().match(trimmed).hasMatch()) {
            if (!condStack.isEmpty())
                condStack.pop_back();
            continue;
        }
        bool active = true;
        for (bool c : condStack) {
            if (!c)
                active = false;
        }
        if (!active)
            continue;
        // `# @` 元数据行只给界面用，不写进执行脚本：uuu 按「`_名字` 记号在
        // 脚本里首次出现的顺序」把 `-b` 位置参数依次代入，若声明行里残留
        // `_mmc_dev` 之类的记号会错位吃掉文件参数。元数据在表单里展示。
        if (trimmed.startsWith(QLatin1String("# @")))
            continue;
        out << substitute(line, effective, fileNames, inlineFileNames);
    }
    return out.join(QLatin1Char('\n'));
}

QStringList fileArguments(const Preset& preset, const QMap<QString, QString>& values)
{
    // uuu 把 `-b` 位置参数依次代入脚本里「每个 `_名字` 记号首次出现」的位置，
    // 所以这里也按渲染后脚本里的出现顺序收集文件参数，保证顺序对得上。
    QMap<QString, QString> effective;
    QSet<QString> fileNames;
    for (const Param& p : preset.params) {
        effective.insert(p.name, effectiveValue(p, values));
        if (isFilePath(p) && visible(p, values))
            fileNames.insert(p.name);
    }
    QStringList args;
    QSet<QString> seen;
    const QString text = render(preset, values);
    QRegularExpressionMatchIterator it = tokenRe().globalMatch(text);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        const QString name = m.captured(1).isEmpty() ? m.captured(2) : m.captured(1);
        if (!fileNames.contains(name) || seen.contains(name))
            continue;
        seen.insert(name);
        const QString value = effective.value(name);
        if (!value.isEmpty())
            args << value;
    }
    return args;
}

QString paramSummary(const Param& param)
{
    QString text = param.description.isEmpty() ? param.name : param.description;
    if (param.required)
        text += QStringLiteral("（必填）");
    // 默认值是另一个参数名（如 _image [_flash.bin]）时不显示，避免露出占位符名。
    if (param.hasDefault && !param.value.isEmpty() && param.ref.isEmpty())
        text += QStringLiteral("  默认：") + param.value;
    return text;
}

} // namespace ScriptPreset
