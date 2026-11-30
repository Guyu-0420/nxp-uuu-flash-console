#pragma once

#include <QMap>
#include <QString>
#include <functional>

class QWidget;
class TaskManager;

struct ReleaseRecipe {
    QString script;
    QString media;
    QMap<QString, QString> files; // Portable relative name -> source file.
    QString error;
};

QWidget* createReleasePanel(TaskManager& tasks, QWidget* parent,
                            std::function<ReleaseRecipe()> currentRecipe);
