// \u6e32\u67d3 presets/ \u4e0b\u6240\u6709\u9884\u8bbe\uff0c\u5199\u51fa <out>/<id>.lst \u4e0e <out>/<id>.args\uff0c
// \u4f9b `uuu -dry -b <out>/<id>.lst $(cat <out>/<id>.args)` \u5e72\u8dd1\u9a8c\u8bc1\u3002
// \u7528\u6cd5\uff1ascript-preset-render <presets-dir> <out-dir>
#include "uuu/ScriptPreset.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <cstdio>

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    if (argc < 3) {
        std::fprintf(stderr, "usage: script-preset-render <presets-dir> <out-dir>\n");
        return 2;
    }
    const QString srcDir = QString::fromLocal8Bit(argv[1]);
    const QDir out(QString::fromLocal8Bit(argv[2]));
    QDir().mkpath(out.absolutePath());
    const QVector<ScriptPreset::Preset> presets = ScriptPreset::loadDir(srcDir);
    for (const ScriptPreset::Preset& preset : presets) {
        QMap<QString, QString> values;
        for (const ScriptPreset::Param& param : preset.params) {
            values.insert(param.name, ScriptPreset::isFilePath(param)
                ? QStringLiteral("C:/x/") + param.name : param.value);
        }
        QFile f(out.filePath(preset.id + QStringLiteral(".lst")));
        f.open(QIODevice::WriteOnly | QIODevice::Truncate);
        f.write(ScriptPreset::render(preset, values).toUtf8());
        QFile a(out.filePath(preset.id + QStringLiteral(".args")));
        a.open(QIODevice::WriteOnly | QIODevice::Truncate);
        a.write(ScriptPreset::fileArguments(preset, values).join(QLatin1Char('\n')).toUtf8());
    }
    std::fprintf(stdout, "rendered %d preset(s) to %s\n", int(presets.size()),
                 qPrintable(out.absolutePath()));
    return 0;
}