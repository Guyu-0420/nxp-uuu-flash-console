#pragma once
#include <QDir>
#include <QJsonObject>

namespace ReleaseStore {
bool validId(const QString& id);
QJsonObject readManifest(const QDir& dir);
QString transfer(const QString& source, const QString& root, QJsonObject meta,
                 bool publish, bool verifyOnly);

// Default share folder and access token, so the release panels are usable without
// manual setup. Both are persisted in QSettings on first use.
QString defaultRoot();
QString defaultToken();
// Seed a built-in sample version when the folder has no valid version yet, so the
// download flow can be demonstrated end to end.
void ensureSample(const QString& root);
}
