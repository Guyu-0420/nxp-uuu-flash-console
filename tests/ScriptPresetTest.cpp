#include "uuu/ScriptPreset.h"

#include <QtTest>

class ScriptPresetTest : public QObject
{
    Q_OBJECT

private slots:
    void optionalAndFixed();
    void requiredMarkerIsEditable();
    void nameDefaultResolvesToOtherParam();
    void renderInlinesValues();
    void renderStripsDeclarationLines();
    void paramSummaryShowsDefault();
    void paramSummaryHidesParamReference();
    void titleFromDirective();
    void enumOptionsAndDefault();
    void modeOptionsKeyLabel();
    void constIsFixed();
    void partitionTargets();
    void conditionalBlocks();
    void bracedSubstitution();
    void conditionalVisibility();
    void kindSegmentSyntax();
    void fileArgumentsInOrder();
    void draftDirectiveParses();
    void rendersShippedPresets();
    void mediumSwitchRendersSdBranch();
    void groupDirectiveParses();
    void boardPresetDtbVisibility();
    void shippedPresetArgsMatchTokens();
    void fileRoleHeuristics();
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

// `# @!名字`：`!` = 必填。必填一律可编辑（哪怕带了默认值），让用户必须给值。
void ScriptPresetTest::requiredMarkerIsEditable()
{
    const QString text = QStringLiteral(
        "uuu_version 1.2.39\n"
        "# @!_image | required image\n"
        "# @!_flash.bin [fallback.bin] | required with default\n"
        "# @_plain | plain optional\n");
    const QVector<ScriptPreset::Param> params = ScriptPreset::parseParams(text);
    QCOMPARE(params.size(), 3);
    QVERIFY(params.at(0).required);
    QVERIFY(params.at(0).editable);
    QVERIFY(!params.at(0).hasDefault);
    // 必填 + 有默认值：仍可编辑（必填优先）
    QVERIFY(params.at(1).required);
    QVERIFY(params.at(1).editable);
    QVERIFY(params.at(1).hasDefault);
    // 普通可选：可编辑，非必填
    QVERIFY(!params.at(2).required);
    QVERIFY(params.at(2).editable);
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

// 文件路径参数：脚本里保留裸占位符（值由 uuu 的 `-b` 位置参数替换）；
// 非路径参数（含默认值 / 引用其他参数）内联。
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
    QVERIFY(rendered.contains(QStringLiteral("SDP: boot -f _flash.bin")));
    QVERIFY(rendered.contains(QStringLiteral("FB: download -f D:/img/boot.bin")));
}

// `# @` 元数据行不写进执行脚本：uuu 按「`_名字` 记号首次出现的顺序」
// 依次代入 `-b` 位置参数，声明行里的 `_名字` 会让文件参数错位。
void ScriptPresetTest::renderStripsDeclarationLines()
{
    const QString text = QStringLiteral(
        "# @_flash.bin | bootloader\n"
        "SDP: boot -f _flash.bin\n");
    const ScriptPreset::Preset preset = ScriptPreset::parsePreset(QStringLiteral("x"), text);
    QMap<QString, QString> values;
    values.insert(QStringLiteral("_flash.bin"), QStringLiteral("boot.bin"));
    const QString rendered = ScriptPreset::render(preset, values);
    QVERIFY(!rendered.contains(QStringLiteral("# @")));
    QVERIFY(rendered.contains(QStringLiteral("SDP: boot -f _flash.bin")));
}

void ScriptPresetTest::paramSummaryShowsDefault()
{
    // 面向用户：有中文说明就只显示说明；字面默认值以「默认：」展示。
    ScriptPreset::Param param;
    param.name = QStringLiteral("_image");
    param.description = QStringLiteral("系统整卡镜像");
    param.value = QStringLiteral("imx93-11x11-evk.dtb");
    param.hasDefault = true;
    param.editable = false;
    const QString summary = ScriptPreset::paramSummary(param);
    QVERIFY(summary.contains(QStringLiteral("系统整卡镜像")));
    QVERIFY(summary.contains(QStringLiteral("默认：imx93-11x11-evk.dtb")));
    QVERIFY(!summary.contains(QStringLiteral("_image")));
}

void ScriptPresetTest::paramSummaryHidesParamReference()
{
    // 默认值是另一个参数名（如 `_image [_flash.bin]`）时不显示，避免露出占位符名。
    ScriptPreset::Param param;
    param.name = QStringLiteral("_image");
    param.value = QStringLiteral("_flash.bin");
    param.ref = QStringLiteral("_flash.bin");
    param.hasDefault = true;
    QVERIFY(!ScriptPreset::paramSummary(param).contains(QStringLiteral("_flash.bin")));
}

void ScriptPresetTest::titleFromDirective()
{
    const QString text = QStringLiteral(
        "uuu_version 1.5.165\n"
        "# @title i.MX95 - eMMC 整卡烧录 (含 DTB 配置)\n"
        "# @file _flash.bin | bootloader\n"
        "SDPS: boot -f ${_flash.bin}\n");
    const ScriptPreset::Preset preset = ScriptPreset::parsePreset(QStringLiteral("01_imx95_emmc_all"), text);
    QCOMPARE(preset.title, QStringLiteral("i.MX95 - eMMC 整卡烧录 (含 DTB 配置)"));
}

void ScriptPresetTest::enumOptionsAndDefault()
{
    const QString text = QStringLiteral(
        "# @enum _dtb_name [imx95-19x19-evk.dtb] | options: imx95-19x19-evk.dtb, imx95-19x19-evk-adv7535.dtb | 目标设备树 (DTB)\n");
    const QVector<ScriptPreset::Param> params = ScriptPreset::parseParams(text);
    QCOMPARE(params.size(), 1);
    QVERIFY(ScriptPreset::isChoice(params.at(0)));
    QVERIFY(params.at(0).editable);
    QVERIFY(params.at(0).hasDefault);
    QCOMPARE(params.at(0).value, QStringLiteral("imx95-19x19-evk.dtb"));
    QCOMPARE(params.at(0).options.size(), 2);
    QCOMPARE(params.at(0).options.at(1).value, QStringLiteral("imx95-19x19-evk-adv7535.dtb"));
    QCOMPARE(params.at(0).description, QStringLiteral("目标设备树 (DTB)"));
}

void ScriptPresetTest::modeOptionsKeyLabel()
{
    const QString text = QStringLiteral(
        "# @mode _dtb_mode [env] | options: env:修改U-Boot环境变量(默认), flash:写入外部DTB文件 | DTB 生效方式\n");
    const QVector<ScriptPreset::Param> params = ScriptPreset::parseParams(text);
    QCOMPARE(params.size(), 1);
    QVERIFY(ScriptPreset::isChoice(params.at(0)));
    QCOMPARE(params.at(0).options.size(), 2);
    QCOMPARE(params.at(0).options.at(0).value, QStringLiteral("env"));
    QCOMPARE(params.at(0).options.at(0).label, QStringLiteral("修改U-Boot环境变量(默认)"));
    QCOMPARE(params.at(0).options.at(1).value, QStringLiteral("flash"));
}

void ScriptPresetTest::constIsFixed()
{
    const QString text = QStringLiteral(
        "# @const _mmc_dev [0] | eMMC 控制器总线号\n");
    const QVector<ScriptPreset::Param> params = ScriptPreset::parseParams(text);
    QCOMPARE(params.size(), 1);
    QVERIFY(params.at(0).kind == ScriptPreset::Kind::Const);
    QVERIFY(!params.at(0).editable);
    QVERIFY(params.at(0).hasDefault);
    QCOMPARE(params.at(0).value, QStringLiteral("0"));
}

void ScriptPresetTest::conditionalBlocks()
{
    const QString text = QStringLiteral(
        "# @mode _dtb_mode [env] | options: env:A, flash:B | way\n"
        "# @if _dtb_mode == env\n"
        "FB: ucmd setenv fdtfile x\n"
        "# @endif\n"
        "# @if _dtb_mode == flash\n"
        "FB: download -f y\n"
        "# @endif\n"
        "FB: done\n");
    const ScriptPreset::Preset preset = ScriptPreset::parsePreset(QStringLiteral("p"), text);
    QMap<QString, QString> env;
    env.insert(QStringLiteral("_dtb_mode"), QStringLiteral("env"));
    const QString renderedEnv = ScriptPreset::render(preset, env);
    QVERIFY(renderedEnv.contains(QStringLiteral("FB: ucmd setenv fdtfile x")));
    QVERIFY(!renderedEnv.contains(QStringLiteral("FB: download -f y")));
    QVERIFY(!renderedEnv.contains(QStringLiteral("@if")));
    QMap<QString, QString> flash;
    flash.insert(QStringLiteral("_dtb_mode"), QStringLiteral("flash"));
    const QString renderedFlash = ScriptPreset::render(preset, flash);
    QVERIFY(!renderedFlash.contains(QStringLiteral("FB: ucmd setenv fdtfile x")));
    QVERIFY(renderedFlash.contains(QStringLiteral("FB: download -f y")));
}

void ScriptPresetTest::bracedSubstitution()
{
    const QString text = QStringLiteral(
        "# @file _flash.bin | bootloader\n"
        "SDPS: boot -scanterm -f \"${_flash.bin}\" -scanlimited 0x800000\n"
        "FB: ucmd setenv mmcdev ${sd_dev}\n");
    const ScriptPreset::Preset preset = ScriptPreset::parsePreset(QStringLiteral("p"), text);
    QMap<QString, QString> values;
    values.insert(QStringLiteral("_flash.bin"), QStringLiteral("D:/img/boot.bin"));
    const QString rendered = ScriptPreset::render(preset, values);
    // 文件参数：去掉 `${}` 与引号，留裸占位符。
    QVERIFY(rendered.contains(QStringLiteral("SDPS: boot -scanterm -f _flash.bin -scanlimited 0x800000")));
    // 非参数占位符（u-boot 变量）原样保留。
    QVERIFY(rendered.contains(QStringLiteral("${sd_dev}")));
}

void ScriptPresetTest::conditionalVisibility()
{
    const QString text = QStringLiteral(
        "# @mode _m [env] | options: env:A, flash:B | way\n"
        "# @file _always | always\n"
        "# @file _only_flash | only in flash\n"
        "FB: download -f \"${_always}\"\n"
        "# @if _m == flash\n"
        "FB: download -f \"${_only_flash}\"\n"
        "# @endif\n");
    const QVector<ScriptPreset::Param> params = ScriptPreset::parseParams(text);
    QCOMPARE(params.size(), 3);
    QMap<QString, QString> env;
    env.insert(QStringLiteral("_m"), QStringLiteral("env"));
    QVERIFY(ScriptPreset::visible(params.at(0), env));
    QVERIFY(ScriptPreset::visible(params.at(1), env));
    QVERIFY(!ScriptPreset::visible(params.at(2), env));
    QMap<QString, QString> flash;
    flash.insert(QStringLiteral("_m"), QStringLiteral("flash"));
    QVERIFY(ScriptPreset::visible(params.at(2), flash));
}

void ScriptPresetTest::kindSegmentSyntax()
{
    const QString text = QStringLiteral(
        "# @_mmc_dev [0] | kind: const | MMC 总线号\n"
        "# @_dtb_name [a.dtb] | kind: enum | options: a.dtb, b.dtb | 设备树\n"
        "# @_flash.bin | 引导镜像\n");
    const QVector<ScriptPreset::Param> params = ScriptPreset::parseParams(text);
    QCOMPARE(params.size(), 3);
    QVERIFY(params.at(0).kind == ScriptPreset::Kind::Const);
    QVERIFY(!params.at(0).editable);
    QCOMPARE(params.at(0).description, QStringLiteral("MMC 总线号"));
    QVERIFY(params.at(1).kind == ScriptPreset::Kind::Enum);
    QVERIFY(params.at(1).editable);
    QCOMPARE(params.at(1).options.size(), 2);
    QCOMPARE(params.at(1).options.at(1).value, QStringLiteral("b.dtb"));
    QCOMPARE(params.at(1).description, QStringLiteral("设备树"));
    QVERIFY(params.at(2).editable);
}

QTEST_MAIN(ScriptPresetTest)
#include "ScriptPresetTest.moc"

// 文件路径参数按渲染后脚本里出现的顺序组成 `-b` 位置参数；隐藏（@if 分支未命中）的跳过。
void ScriptPresetTest::fileArgumentsInOrder()
{
    const QString text = QStringLiteral(
        "# @file _flash.bin | bootloader\n"
        "# @file _image | image\n"
        "# @const _mmc_dev [0] | dev\n"
        "# @mode _m [env] | options: env:A, flash:B | way\n"
        "# @file _custom_dtb | dtb\n"
        "SDP: boot -f _flash.bin\n"
        "FB: flash -raw2sparse all _image\n"
        "# @if _m == flash\n"
        "FB: download -f \"${_custom_dtb}\"\n"
        "# @endif\n");
    const ScriptPreset::Preset preset = ScriptPreset::parsePreset(QStringLiteral("p"), text);
    QMap<QString, QString> values;
    values.insert(QStringLiteral("_flash.bin"), QStringLiteral("b.bin"));
    values.insert(QStringLiteral("_image"), QStringLiteral("i.wic"));
    values.insert(QStringLiteral("_custom_dtb"), QStringLiteral("c.dtb"));
    values.insert(QStringLiteral("_m"), QStringLiteral("env"));
    QCOMPARE(ScriptPreset::fileArguments(preset, values),
             QStringList({QStringLiteral("b.bin"), QStringLiteral("i.wic")}));
    values.insert(QStringLiteral("_m"), QStringLiteral("flash"));
    QCOMPARE(ScriptPreset::fileArguments(preset, values),
             QStringList({QStringLiteral("b.bin"), QStringLiteral("i.wic"),
                          QStringLiteral("c.dtb")}));
}

// `# @draft`：未验证模板标记，不是参数。
void ScriptPresetTest::draftDirectiveParses()
{
    const QString text = QStringLiteral(
        "uuu_version 1.5.165\n"
        "# @title x\n"
        "# @draft 未验证\n"
        "# @_image | image\n");
    const ScriptPreset::Preset preset = ScriptPreset::parsePreset(QStringLiteral("x"), text);
    QVERIFY(preset.draft);
    QCOMPARE(preset.params.size(), 1);
    QCOMPARE(preset.params.at(0).name, QStringLiteral("_image"));
}

// 「目标介质」下拉：选 sd 走 SD 分支（mmc dev 1），eMMC 专属行（partconf）被裁掉，
// `_mmc_dev` 行随之隐藏；两种介质都要的文件参数个数不变。
void ScriptPresetTest::mediumSwitchRendersSdBranch()
{
    const QString text = QStringLiteral(
        "# @file _flash.bin | bootloader\n"
        "# @file _image | image\n"
        "# @mode _medium [emmc] | options: emmc:eMMC, sd:SD | medium\n"
        "# @const _mmc_dev [0] | emmc dev\n"
        "SDPS: boot -f _flash.bin\n"
        "FB: flash -raw2sparse all _image\n"
        "# @if _medium == emmc\n"
        "FB: ucmd mmc dev ${_mmc_dev}\n"
        "# @endif\n"
        "# @if _medium == sd\n"
        "FB: ucmd mmc dev 1\n"
        "# @endif\n"
        "# @if _medium == emmc\n"
        "FB: ucmd mmc partconf ${_mmc_dev} 0 1 0\n"
        "# @endif\n");
    const ScriptPreset::Preset preset = ScriptPreset::parsePreset(QStringLiteral("p"), text);

    QMap<QString, QString> emmc;
    emmc.insert(QStringLiteral("_flash.bin"), QStringLiteral("b.bin"));
    emmc.insert(QStringLiteral("_image"), QStringLiteral("i.wic"));
    emmc.insert(QStringLiteral("_medium"), QStringLiteral("emmc"));
    const QString emmcText = ScriptPreset::render(preset, emmc);
    QVERIFY(emmcText.contains(QStringLiteral("mmc dev 0")));
    QVERIFY(emmcText.contains(QStringLiteral("partconf 0")));

    QMap<QString, QString> sd = emmc;
    sd.insert(QStringLiteral("_medium"), QStringLiteral("sd"));
    const QString sdText = ScriptPreset::render(preset, sd);
    QVERIFY(sdText.contains(QStringLiteral("mmc dev 1")));
    QVERIFY(!sdText.contains(QStringLiteral("partconf")));
    // `_mmc_dev` 只在 eMMC 分支出现：切到 SD 后表单里隐藏。
    QCOMPARE(ScriptPreset::visible(preset.params.at(3), sd), false);
    QCOMPARE(ScriptPreset::visible(preset.params.at(3), emmc), true);
    // 两种介质都要 `_flash.bin` / `_image`：文件参数个数不变。
    QCOMPARE(ScriptPreset::fileArguments(preset, sd).size(), 2);
}

// `# @group`：下拉框分组标题，不是参数；不写时为空。
void ScriptPresetTest::groupDirectiveParses()
{
    const QString text = QStringLiteral(
        "# @group 整卡烧录\n"
        "# @title x\n"
        "# @file _image | image\n");
    const ScriptPreset::Preset preset = ScriptPreset::parsePreset(QStringLiteral("x"), text);
    QCOMPARE(preset.group, QStringLiteral("整卡烧录"));
    QCOMPARE(preset.title, QStringLiteral("x"));
    QCOMPARE(preset.params.size(), 1);
}

// 整卡预设的 DTB 关联显隐：选「修改 U-Boot 环境变量」时只出「目标设备树」下拉，
// 选「写入外部 DTB 文件」时只出「本地 DTB 文件」，两者不共存。
void ScriptPresetTest::boardPresetDtbVisibility()
{
    const QVector<ScriptPreset::Preset> presets = ScriptPreset::loadDir(QStringLiteral(PRESET_DIR));
    int checked = 0;
    for (const ScriptPreset::Preset& preset : presets) {
        auto find = [&preset](const QString& name) {
            for (int i = 0; i < preset.params.size(); ++i) {
                if (preset.params.at(i).name == name)
                    return i;
            }
            return -1;
        };
        if (find(QStringLiteral("_dtb_mode")) < 0)
            continue;
        ++checked;
        const int nameIndex = find(QStringLiteral("_dtb_name"));
        const int fileIndex = find(QStringLiteral("_custom_dtb"));
        QVERIFY2(nameIndex >= 0, qPrintable(preset.id));
        QVERIFY2(fileIndex >= 0, qPrintable(preset.id));

        QMap<QString, QString> values;
        for (const ScriptPreset::Param& p : preset.params)
            values.insert(p.name, ScriptPreset::isFilePath(p)
                ? QStringLiteral("C:/x/") + p.name : p.value);

        values.insert(QStringLiteral("_dtb_mode"), QStringLiteral("env"));
        QVERIFY2(ScriptPreset::visible(preset.params.at(nameIndex), values), qPrintable(preset.id));
        QVERIFY2(!ScriptPreset::visible(preset.params.at(fileIndex), values), qPrintable(preset.id));
        const QString envText = ScriptPreset::render(preset, values);
        QVERIFY2(envText.contains(QStringLiteral("setenv fdtfile ")), qPrintable(preset.id));
        QVERIFY2(!envText.contains(QStringLiteral("fatwrite")), qPrintable(preset.id));

        values.insert(QStringLiteral("_dtb_mode"), QStringLiteral("flash"));
        QVERIFY2(!ScriptPreset::visible(preset.params.at(nameIndex), values), qPrintable(preset.id));
        QVERIFY2(ScriptPreset::visible(preset.params.at(fileIndex), values), qPrintable(preset.id));
        const QString flashText = ScriptPreset::render(preset, values);
        QVERIFY2(flashText.contains(QStringLiteral("fatwrite")), qPrintable(preset.id));
        // 外部 DTB 分支不依赖被隐藏的 `_dtb_name`。
        QVERIFY2(!flashText.contains(QStringLiteral("${_dtb_name}")), qPrintable(preset.id));
    }
    QVERIFY(checked >= 3);
}

// 每个随程序打包的预设：渲染后脚本里的「`_名字` 记号集合」
// 必须等于「可见的文件参数」，且两者顺序一致（uuu 按此顺序依次代入位置参数）。
void ScriptPresetTest::shippedPresetArgsMatchTokens()
{
    const QVector<ScriptPreset::Preset> presets = ScriptPreset::loadDir(QStringLiteral(PRESET_DIR));
    QVERIFY(!presets.isEmpty());
    for (const ScriptPreset::Preset& preset : presets) {
        QMap<QString, QString> values;
        for (const ScriptPreset::Param& p : preset.params) {
            values.insert(p.name, ScriptPreset::isFilePath(p)
                ? QStringLiteral("C:/x/") + p.name : p.value);
        }
        const QString text = ScriptPreset::render(preset, values);
        QStringList tokens;
        static const QRegularExpression re(QStringLiteral("(?<![\\w.+{-])_[A-Za-z0-9_.+-]+"));
        QRegularExpressionMatchIterator it = re.globalMatch(text);
        while (it.hasNext()) {
            const QString tok = it.next().captured(0);
            if (!tokens.contains(tok))
                tokens << tok;
        }
        const QStringList args = ScriptPreset::fileArguments(preset, values);
        QCOMPARE(tokens.size(), args.size());
        for (int i = 0; i < args.size(); ++i) {
            QCOMPARE(tokens.at(i), args.at(i).section(QLatin1Char('/'), -1));
        }
    }
}

// 随程序打包的 presets/ 全部渲染：文件参数保留裸占位符
// （不内联 `${}` / 引号），非文件参数内联，文件参数按出现顺序进 `-b` 参数。
void ScriptPresetTest::rendersShippedPresets()
{
    const QVector<ScriptPreset::Preset> presets = ScriptPreset::loadDir(QStringLiteral(PRESET_DIR));
    QVERIFY(!presets.isEmpty());
    for (const ScriptPreset::Preset& preset : presets) {
        QMap<QString, QString> values;
        for (const ScriptPreset::Param& param : preset.params) {
            values.insert(param.name, ScriptPreset::isFilePath(param)
                ? QStringLiteral("C:/x/") + param.name : param.value);
        }
        const QString text = ScriptPreset::render(preset, values);
        const QStringList args = ScriptPreset::fileArguments(preset, values);
        for (const ScriptPreset::Param& param : preset.params) {
            // 只检查可见的文件参数：隐藏（@if 未命中）的不会出现在脚本里。
            if (!ScriptPreset::isFilePath(param) || !ScriptPreset::visible(param, values))
                continue;
            // 文件参数：脚本里只能出现裸占位符。
            QVERIFY2(text.contains(param.name), qPrintable(preset.id + " " + param.name));
            QVERIFY2(!text.contains(QStringLiteral("${") + param.name + QStringLiteral("}")),
                     qPrintable(preset.id + " ${" + param.name + "}"));
            QVERIFY2(!text.contains(QStringLiteral("\"") + param.name + QStringLiteral("\"")),
                     qPrintable(preset.id + " \"" + param.name + "\""));
        }
        // 参数列表只收可见的文件参数。
        for (const QString& arg : args)
            QVERIFY2(arg.startsWith(QStringLiteral("C:/x/")), qPrintable(arg));
        // 不能把非参数的 u-boot 变量当参数传。
        for (const QString& arg : args)
            QVERIFY2(!arg.startsWith(QStringLiteral("${")), qPrintable(arg));
    }
}

// 引导镜像 / 整卡镜像填反的识别：按文件名判断角色（.wic/.img = 整卡，imx-boot/*-flash_* = 引导）。
void ScriptPresetTest::fileRoleHeuristics()
{
    QVERIFY(ScriptPreset::looksLikeWholeCardImage(
        QStringLiteral("C:/x/imx-image-full-imx8mpevk.wic")));
    QVERIFY(ScriptPreset::looksLikeWholeCardImage(
        QStringLiteral("C:/x/imx-image-full-imx8mpevk.wic.zst")));
    QVERIFY(ScriptPreset::looksLikeWholeCardImage(QStringLiteral("C:/x/sd.img")));
    QVERIFY(!ScriptPreset::looksLikeWholeCardImage(
        QStringLiteral("C:/x/imx-boot-imx8mpevk-sd.bin-flash_evk")));
    // 目录名里有 img 不算：只看文件名。
    QVERIFY(!ScriptPreset::looksLikeWholeCardImage(
        QStringLiteral("C:/img/imx-boot-imx8mpevk-sd.bin-flash_evk")));

    QVERIFY(ScriptPreset::looksLikeBootloader(
        QStringLiteral("C:/x/imx-boot-imx8mpevk-sd.bin-flash_evk")));
    QVERIFY(ScriptPreset::looksLikeBootloader(
        QStringLiteral("C:/x/imx-boot-imx93evk-sd.bin-flash_singleboot")));
    QVERIFY(ScriptPreset::looksLikeBootloader(
        QStringLiteral("C:/x/imx-boot-imx95-19x19-lpddr5-evk-sd.bin-flash_a55")));
    QVERIFY(!ScriptPreset::looksLikeBootloader(
        QStringLiteral("C:/x/imx-image-full-imx8mpevk.wic")));
}

void ScriptPresetTest::partitionTargets()
{
    const auto presets = ScriptPreset::loadDir(QStringLiteral(PRESET_DIR));
    bool boot = false, kernel = false;
    for (const auto& p : presets) {
        if (p.id == "05_part_bootloader") {
            boot = true;
            for (const QString medium : {QStringLiteral("sd"), QStringLiteral("emmc")}) {
                const bool sd = medium == "sd";
                const auto script = ScriptPreset::render(p, {{"_target_medium", medium}});
                QVERIFY(script.contains(sd ? "mmc dev ${sd_dev}" : "mmc dev ${emmc_dev}"));
                QVERIFY(!script.contains(sd ? "${emmc_dev}" : "${sd_dev}"));
                QVERIFY(script.contains("else false"));
                QCOMPARE(script.contains("mmc partconf"), !sd);
                QVERIFY(!script.contains("mmc dev 0"));
            }
        }
        if (p.id == "06_part_kernel_dtb") {
            kernel = true;
            for (bool inlineFiles : {true, false}) {
                const auto script = ScriptPreset::render(p, {{"_mmc_dev","3"},{"_boot_part","2"},
                    {"_dtb_name","custom.dtb"},{"_update_dtb","yes"}}, inlineFiles);
                QVERIFY(script.contains("fatwrite mmc 3:2"));
                QVERIFY(script.contains("setenv fdtfile custom.dtb"));
            }
        }
    }
    QVERIFY(boot && kernel);
}
