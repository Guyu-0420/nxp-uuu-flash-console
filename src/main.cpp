#include "gui/MainWindow.h"

#include <QApplication>
#include <QComboBox>
#include <QEvent>
#include <QFont>
#include <QFontDatabase>
#include <QString>
#include <QVector>

namespace {

// 下拉框只允许点击选择：鼠标滚轮滑过时不改变当前项，避免误触改值。
class NoWheelComboFilter : public QObject
{
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (event->type() == QEvent::Wheel && qobject_cast<QComboBox*>(watched))
            return true;
        return QObject::eventFilter(watched, event);
    }
};

} // namespace

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
#if defined(Q_OS_WIN)
    // Windows 默认字体没有中文字形，Qt 会回退到宋体，小字号发虚。显式用微软雅黑。
    const QStringList cjkFonts = {QStringLiteral("Microsoft YaHei UI"),
                                 QStringLiteral("Microsoft YaHei"),
                                 QStringLiteral("Microsoft JhengHei UI")};
    const QStringList installed = QFontDatabase::families();
    for (const QString& family : cjkFonts) {
        if (!installed.contains(family, Qt::CaseInsensitive))
            continue;
        QFont font(family);
        font.setPointSizeF(9.5);
        app.setFont(font);
        break;
    }
#endif
    QApplication::setOrganizationName(QStringLiteral("UUUFlashConsole"));
    QApplication::setApplicationName(QStringLiteral("UUUFlashConsole"));
    // 全局拦截下拉框滚轮事件（含运行时动态创建的），只保留点击选择。
    NoWheelComboFilter noWheelCombo;
    app.installEventFilter(&noWheelCombo);
    qRegisterMetaType<DeviceInfo>();
    qRegisterMetaType<TaskRecord>();
    qRegisterMetaType<FlashError>();
    qRegisterMetaType<QVector<DeviceInfo>>();

    bool headless = false;
    for (int i = 1; i < argc; ++i) {
        if (QString::fromLocal8Bit(argv[i]) == QLatin1String("--headless"))
            headless = true;
    }
    MainWindow window;
    if (!headless)
        window.show();
    return app.exec();
}
