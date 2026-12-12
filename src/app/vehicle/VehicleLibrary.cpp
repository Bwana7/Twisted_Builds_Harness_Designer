// SPDX-License-Identifier: GPL-3.0-or-later
#include "vehicle/VehicleLibrary.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QStandardPaths>

#include <algorithm>

namespace tbh::app::vehicleLibrary {

namespace {

class Tr
{
    Q_DECLARE_TR_FUNCTIONS(tbh::app::VehicleLibrary)
};

std::vector<Entry> readDir(const QString &dir, bool builtIn, QStringList *warnings)
{
    std::vector<Entry> out;
    const QStringList files = QDir(dir).entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    for (const QString &name : files) {
        const QString path = dir + u'/' + name;
        QFile file(path);
        QString error;
        if (!file.open(QIODevice::ReadOnly)) {
            error = file.errorString();
        } else if (auto package = vehicle::readPackage(file.readAll(), &error)) {
            out.push_back({std::move(*package), path, builtIn});
            continue;
        }
        if (warnings)
            *warnings << Tr::tr("Vehicle package %1 could not be read: %2").arg(QDir::toNativeSeparators(path), error);
    }
    std::sort(out.begin(), out.end(), [](const Entry &a, const Entry &b) { return a.package.title() < b.package.title(); });
    return out;
}

} // namespace

QString userVehicleDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/vehicles");
}

std::vector<Entry> load(QStringList *warnings)
{
    std::vector<Entry> entries = readDir(QStringLiteral(":/vehicles"), true, warnings);
    for (Entry &user : readDir(userVehicleDir(), false, warnings)) {
        const auto same = std::find_if(entries.begin(), entries.end(),
                                       [&](const Entry &e) { return e.package.id == user.package.id; });
        if (same != entries.end())
            *same = std::move(user);
        else
            entries.push_back(std::move(user));
    }
    return entries;
}

} // namespace tbh::app::vehicleLibrary
