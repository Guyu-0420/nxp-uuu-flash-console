#pragma once
#include <QDir>
#include <QJsonObject>

namespace ReleaseStore {
bool validId(const QString& id);
QJsonObject readManifest(const QDir& dir);
QString transfer(const QString& source, const QString& root, QJsonObject meta,
                 bool publish, bool verifyOnly);
}
