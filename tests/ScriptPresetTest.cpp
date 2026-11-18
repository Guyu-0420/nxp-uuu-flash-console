#include "uuu/ScriptPreset.h"

#include <QtTest>

class ScriptPresetTest : public QObject
{
    Q_OBJECT

private slots:
    void optionalAndFixed();
    void nameDefaultResolvesToOtherParam();
    void renderInlinesValues();
    void renderKeepsDeclarationLines();
    void paramSummaryShowsDefault();
};

void ScriptPresetTest::optionalAndFixed()
{
    const QString text = QStringLiteral(
        "uuu_version 1.2.39\n"
        "# @_flash.bin | bootloader\n"
        "# @_image [_flash.bin] | image\n"
        "SDP: boot -f _flash.bin\n");
    const QVector<ScriptPreset::Param> params = ScriptPreset::parseParams(text);
    QCOMPARE(params.size(), 2);
    QVERIFY(params.at(0).editable);
    QVERIFY(!params.at(0).hasDefault);
    QVERIFY(params.at(0).value.isEmpty());
    QVERIFY(!params.at(1).editable);
    QVERIFY(params.at(1).hasDefault);
    QCOMPARE(params.at(1).ref, QStringLiteral("_flash.bin"));
}

void ScriptPresetTest::nameDefaultResolvesToOtherParam()
{
    const QString text = QStringLiteral(
        "# @_image | image\n"
        "# @_filename [_image] | name\n");
    const QVector<ScriptPreset::Param> params = ScriptPreset::parseParams(text);
    QCOMPARE(params.size(), 2);
    QCOMPARE(params.at(1).ref, QStringLiteral("_image"));
}

void ScriptPresetTest::renderInlinesValues()
{
    const QString text = QStringLiteral(
        "uuu_version 1.2.39\n"
        "# @_flash.bin | bootloader\n"
        "# @_image [_flash.bin] | image\n"
        "SDP: boot -f _flash.bin\n"
        "FB: download -f _image\n");
    const ScriptPreset::Preset preset = ScriptPreset::parsePreset(QStringLiteral("nand"), text);
    QMap<QString, QString> values;
    values.insert(QStringLiteral("_flash.bin"), QStringLiteral("D:/img/boot.bin"));
    const QString rendered = ScriptPreset::render(preset, values);
    QVERIFY(rendered.contains(QStringLiteral("SDP: boot -f D:/img/boot.bin")));
    QVERIFY(rendered.contains(QStringLiteral("FB: download -f D:/img/boot.bin")));
    QVERIFY(!rendered.contains(QStringLiteral("boot -f _flash.bin")));
    QVERIFY(!rendered.contains(QStringLiteral("download -f _flash.bin")));
}

void ScriptPresetTest::renderKeepsDeclarationLines()
{
    const QString text = QStringLiteral(
        "# @_flash.bin | bootloader\n"
        "SDP: boot -f _flash.bin\n");
    const ScriptPreset::Preset preset = ScriptPreset::parsePreset(QStringLiteral("x"), text);
    QMap<QString, QString> values;
    values.insert(QStringLiteral("_flash.bin"), QStringLiteral("boot.bin"));
    const QString rendered = ScriptPreset::render(preset, values);
    QVERIFY(rendered.contains(QStringLiteral("# @_flash.bin | bootloader")));
    QVERIFY(rendered.contains(QStringLiteral("SDP: boot -f boot.bin")));
}

void ScriptPresetTest::paramSummaryShowsDefault()
{
    ScriptPreset::Param param;
    param.name = QStringLiteral("_image");
    param.value = QStringLiteral("_flash.bin");
    param.hasDefault = true;
    param.editable = false;
    QVERIFY(ScriptPreset::paramSummary(param).contains(QStringLiteral("[_flash.bin]")));
}

QTEST_MAIN(ScriptPresetTest)
#include "ScriptPresetTest.moc"
