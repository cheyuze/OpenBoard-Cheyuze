// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include "frameworks/UBPlatformUtils.h"

namespace UBTeaching {
// Built-in aliases are presentation only: drag/drop, opened lessons and
// favorites must continue to use the original tool IDs and local URLs.
inline const QJsonObject &teachingCatalog()
{
    static const QJsonObject catalog = [] {
        QFile file(UBPlatformUtils::applicationResourcesDirectory()
                   + QStringLiteral("/library/teaching-catalog.json"));
        if (!file.open(QIODevice::ReadOnly))
            return QJsonObject{};
        return QJsonDocument::fromJson(file.readAll()).object();
    }();
    return catalog;
}

inline QString bundledPath(const QString &fileName)
{
    static const QString prefix = QDir::cleanPath(UBPlatformUtils::applicationResourcesDirectory()
                                                 + QStringLiteral("/library")) + '/';
    const auto filePath = QDir::cleanPath(fileName);
    return filePath.startsWith(prefix) ? filePath.mid(prefix.size()) : QString();
}

}
