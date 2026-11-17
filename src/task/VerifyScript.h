#pragma once

#include <QString>
#include <QStringLiteral>

#include "task/TaskRecord.h"

// 读回校验脚本正文（uuu -b 用的 .lst）：按介质拼读命令与起始偏移。
// SD / eMMC：mmc read 逐段比，跳过前 8MB（sd_all / emmc_all 把启动文件覆盖进前 8MB）。
// NVMe：整卡按原样写，nvme read 从 0 比。
// QSPI：只写启动文件，sf read 从 0 比启动文件本身。
namespace VerifyScript {

inline QString body(const QString& media)
{
    const QString key = media.toLower();
    if (key == QLatin1String("nvme")) {
        return QStringLiteral(
            "uuu_version 1.5.243\n"
            "\n"
            "# @_image                | wic image to verify (read back and compare CRC32)\n"
            "\n"
            "FB: ucmd pci\n"
            "FB: ucmd nvme scan\n"
            "FB: crc -f _image -format \"nvme read $loadaddr\" -blksz 512\n"
            "FB: done\n");
    }
    if (key == QLatin1String("qspi")) {
        return QStringLiteral(
            "uuu_version 1.5.243\n"
            "\n"
            "# @_image                | flexspi bootloader to verify (read back and compare CRC32)\n"
            "\n"
            "FB: ucmd sf probe\n"
            "FB: crc -f _image -format \"sf read $loadaddr\" -blksz 1\n"
            "FB: done\n");
    }
    const QString deviceVar = key == QLatin1String("emmc") ? QStringLiteral("${emmc_dev}")
                                                           : QStringLiteral("${sd_dev}");
    const quint64 skip = mediaVerifySkipBytes(key);
    if (skip == 0) {
        return QStringLiteral(
            "uuu_version 1.5.243\n"
            "\n"
            "# @_image                | wic image to verify (read back and compare CRC32)\n"
            "\n"
            "FB: ucmd setenv fastboot_dev mmc\n"
            "FB: ucmd setenv mmcdev %1\n"
            "FB: ucmd mmc dev %1\n"
            "FB: crc -f _image\n"
            "FB: done\n").arg(deviceVar);
    }
    return QStringLiteral(
        "uuu_version 1.5.243\n"
        "\n"
        "# @_image                | wic image to verify (read back and compare CRC32)\n"
        "\n"
        "FB: ucmd setenv fastboot_dev mmc\n"
        "FB: ucmd setenv mmcdev %1\n"
        "FB: ucmd mmc dev %1\n"
        "FB: crc -f _image -seek %2 -skip %2\n"
        "FB: done\n").arg(deviceVar, QStringLiteral("0x%1").arg(skip, 0, 16));
}

} // namespace VerifyScript
