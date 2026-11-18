#include "uuu/ScriptPreset.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>

namespace ScriptPreset {

namespace {

// 参数名允许字母数字、下划线、点、减号、加号（如 imx93-11x11-evk-flexspi-nand-m2.dtb）。
bool isParamChar(QChar ch)
{
    return ch.isLetterOrNumber() || ch == QLatin1Char('_') || ch == QLatin1Char('.')
        || ch == QLatin1Char('-') || ch == QLatin1Char('+');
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

// 单个参数的实际取值：可选参数取用户值；固定参数取默认值；默认值是参数名时取那个参数的值。
QString effectiveValue(const Param& param, const QMap<QString, QString>& values)
{
    if (!param.hasDefault)
        return values.value(param.name, QString());
    if (!param.ref.isEmpty())
        return values.value(param.ref, param.value);
    return param.value;
}

} // namespace

QVector<Param> parseParams(const QString& scriptText)
{
    QVector<Param> params;
    const QStringList lines = scriptText.split(QLatin1Char('\n'));
    const QRegularExpression re(
        QStringLiteral("^\\s*#\\s*@(!?)([A-Za-z0-9_.+-]+)\\s*(?:\\[([^\\]]*)\\])?\\s*(?:\\|\\s*(.*))?$"));
    for (const QString& line : lines) {
        const QRegularExpressionMatch m = re.match(line);
        if (!m.hasMatch())
            continue;
        Param p;
        p.name = m.captured(2);
        if (p.name.isEmpty())
            continue;
        p.description = m.captured(4).trimmed();
        p.hasDefault = m.hasCaptured(3);
        p.value = p.hasDefault ? m.captured(3).trimmed() : QString();
        p.editable = !p.hasDefault;
        params.push_back(p);
    }
    // 有默认值且默认值是另一个参数名时，记下引用（渲染时再取那个参数的值）。
    for (Param& p : params) {
        if (p.hasDefault && !p.value.isEmpty())
            p.ref = resolveRef(params, p.value);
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
    if (preset.title.isEmpty())
        preset.title = id;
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

QString render(const Preset& preset, const QMap<QString, QString>& values)
{
    // 长名字先替换，避免 `_image` 先命中 `_image_x`。
    QStringList names;
    for (const Param& p : preset.params)
        names << p.name;
    std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) {
        return a.size() > b.size();
    });

    // 先算每个参数的实际取值（含 `[_flash.bin]` 这类引用）。
    QMap<QString, QString> effective;
    for (const Param& p : preset.params)
        effective.insert(p.name, effectiveValue(p, values));

    QStringList out;
    const QStringList lines = preset.scriptText.split(QLatin1Char('\n'));
    for (const QString& line : lines) {
        // `# @` 声明行原样保留，方便人看。
        if (line.trimmed().startsWith(QLatin1String("# @"))) {
            out << line;
            continue;
        }
        QString text = line;
        for (const QString& name : names) {
            const QString value = effective.value(name, QString());
            if (value.isEmpty())
                continue;
            int from = 0;
            while (true) {
                const int at = text.indexOf(name, from);
                if (at < 0)
                    break;
                const QChar before = at > 0 ? text.at(at - 1) : QChar();
                const QChar after = at + name.size() < text.size() ? text.at(at + name.size()) : QChar();
                if (!isParamChar(before) && !isParamChar(after)) {
                    text.replace(at, name.size(), value);
                    from = at + value.size();
                } else {
                    from = at + name.size();
                }
            }
        }
        out << text;
    }
    return out.join(QLatin1Char('\n'));
}

QString paramSummary(const Param& param)
{
    QString text = param.name;
    if (param.hasDefault && !param.value.isEmpty())
        text += QStringLiteral("  [") + param.value + QLatin1Char(']');
    if (!param.description.isEmpty())
        text += QStringLiteral("  ") + param.description;
    return text;
}

} // namespace ScriptPreset
