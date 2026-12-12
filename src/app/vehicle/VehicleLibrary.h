// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "vehicle/VehiclePackage.h"

#include <QStringList>

#include <vector>

// The vehicle packages the app can show: the ones shipped with it (resources, :/vehicles)
// and the user's own (vehicles/ in the app data folder, *.json).
namespace tbh::app::vehicleLibrary {

struct Entry
{
    vehicle::Package package;
    QString path;
    bool builtIn = false;
};

QString userVehicleDir();
// Built-in packages first, then the user's, each sorted by title. A user package with the
// id of a built-in one replaces it. Files that cannot be read are left out, with the reason
// in `warnings`.
std::vector<Entry> load(QStringList *warnings);

} // namespace tbh::app::vehicleLibrary
