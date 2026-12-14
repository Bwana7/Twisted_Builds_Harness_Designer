// SPDX-License-Identifier: GPL-3.0-or-later
#include "LibraryStore.h"

#include "io/HarnessJson.h"
#include "model/Library.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>

#include <algorithm>

namespace tbh::app::libraryStore {

namespace {
// Translation context for this file (picked up by lupdate).
class Tr
{
    Q_DECLARE_TR_FUNCTIONS(tbh::app::LibraryStore)
};
} // namespace

namespace {

// Set once the seed connector parts have been added to an existing user library.
constexpr auto kConnectorPartsSeededKey = "library/connectorPartsSeeded";

// Adds the seed connector parts to a library from before they existed.
Library withSeedConnectorParts(const Library &library)
{
    if (QSettings().value(QLatin1StringView(kConnectorPartsSeededKey)).toBool())
        return library;
    const Library seed = defaultLibrary();
    Library parts;
    parts.connectorParts = seed.connectorParts;
    parts.pinParts = seed.pinParts;
    const Library merged = mergeLibraries(library, parts);
    if (merged == library || saveUserLibrary(merged, nullptr)) {
        QSettings().setValue(QLatin1StringView(kConnectorPartsSeededKey), true);
        return merged;
    }
    return library; // not saved: try again next time
}

// Revision of the seed's part data the user library has been brought up to (see
// withSeedUpdates). 2: contact sizes, ratings, mating parts and flange receptacles.
// 3: component parts. 4: Eaton 31S-002-0 and its 32006 output connectors. 5: MS3 ports
// placed from the MS3X hardware manual's photos. 6: Eaton RTMR 15305-5-2-4 and Metri-Pack 280
// tangless terminals, seals and plug. 7: the 1965 Corvair factory electrical parts kept on
// Aaron's car and a BCI Group 24 battery (examples/corvair/factory_parts.yml). 8: the Corvair
// EFI build's aftermarket and fabricated parts (examples/corvair/aftermarket_parts.yml).
// 9: Corvair crank sensor chosen (Honeywell SNDH-H3P-G01), coil wiring decided, master
// disconnect withdrawn.
constexpr auto kSeedRevisionKey = "library/seedRevision";
constexpr int kSeedRevision = 10;

} // namespace

Library withSeedUpdates(const Library &library, const Library &seed, const std::vector<ComponentPart> &retired)
{
    Library updated = library;
    for (const ConnectorPart &s : seed.connectorParts) {
        auto it = std::find_if(updated.connectorParts.begin(), updated.connectorParts.end(),
                               [&](const ConnectorPart &p) { return p.partNumber == s.partNumber; });
        if (it == updated.connectorParts.end()) {
            updated.connectorParts.push_back(s);
            continue;
        }
        if (it->contactSize.isEmpty())
            it->contactSize = s.contactSize;
        if (it->matingPart.isEmpty())
            it->matingPart = s.matingPart;
        if (it->source.isEmpty())
            it->source = s.source;
        it->panelMount = it->panelMount || s.panelMount;
        for (const QString &t : s.terminals) {
            if (!it->terminals.contains(t))
                it->terminals << t;
        }
    }
    for (const PinPart &s : seed.pinParts) {
        auto it = std::find_if(updated.pinParts.begin(), updated.pinParts.end(), [&](const PinPart &p) {
            return p.kind == s.kind && p.partNumber == s.partNumber;
        });
        if (it == updated.pinParts.end()) {
            updated.pinParts.push_back(s);
            continue;
        }
        if (it->contactSize.isEmpty())
            it->contactSize = s.contactSize;
        if (!it->ratedCurrentA)
            it->ratedCurrentA = s.ratedCurrentA;
        if (it->source.isEmpty())
            it->source = s.source;
        if (!it->insulationMinMm && !it->insulationMaxMm) {
            it->insulationMinMm = s.insulationMinMm;
            it->insulationMaxMm = s.insulationMaxMm;
        }
    }
    // Component parts: added when missing, replaced when still an earlier seed version; one
    // the user has changed is theirs. A part withdrawn from the seed goes too, if the user
    // still has it exactly as the seed shipped it.
    for (const ComponentPart &s : seed.componentParts) {
        auto it = std::find_if(updated.componentParts.begin(), updated.componentParts.end(),
                               [&](const ComponentPart &p) { return p.partNumber == s.partNumber; });
        if (it == updated.componentParts.end())
            updated.componentParts.push_back(s);
        else if (std::find(retired.begin(), retired.end(), *it) != retired.end())
            *it = s;
    }
    std::erase_if(updated.componentParts, [&](const ComponentPart &p) {
        return !seed.componentPart(p.partNumber) && std::find(retired.begin(), retired.end(), p) != retired.end();
    });
    return updated;
}

namespace {

// Brings a user library up to the seed's current part data, once per revision.
Library withSeedRevision(const Library &library)
{
    if (QSettings().value(QLatin1StringView(kSeedRevisionKey)).toInt() >= kSeedRevision)
        return library;
    const Library merged = withSeedUpdates(library, defaultLibrary(), retiredSeedComponentParts());
    if (merged == library || saveUserLibrary(merged, nullptr)) {
        QSettings().setValue(QLatin1StringView(kSeedRevisionKey), kSeedRevision);
        return merged;
    }
    return library; // not saved: try again next time
}

} // namespace

QString userLibraryPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/library.json");
}

Library defaultLibrary()
{
    QFile file(QStringLiteral(":/default-library/library.json"));
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return io::deserializeLibrary(file.readAll(), nullptr).value_or(Library{});
}

std::vector<ComponentPart> retiredSeedComponentParts()
{
    std::vector<ComponentPart> out;
    QFile file(QStringLiteral(":/default-library/seed-history.json"));
    if (!file.open(QIODevice::ReadOnly))
        return out;
    const QJsonObject history = QJsonDocument::fromJson(file.readAll()).object();
    const QJsonArray versions = history.value(QStringLiteral("versions")).toArray();
    for (const QJsonValue &version : versions) {
        const auto library = io::deserializeLibrary(QJsonDocument(version.toObject()).toJson(), nullptr);
        if (library)
            out.insert(out.end(), library->componentParts.begin(), library->componentParts.end());
    }
    return out;
}

Library loadUserLibrary(QString *warning)
{
    QFile file(userLibraryPath());
    if (!file.exists()) {
        QSettings().setValue(QLatin1StringView(kConnectorPartsSeededKey), true); // the seed has them
        QSettings().setValue(QLatin1StringView(kSeedRevisionKey), kSeedRevision);
        return defaultLibrary();
    }
    QString error;
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
    } else if (auto library = io::deserializeLibrary(file.readAll(), &error)) {
        file.close();
        return withSeedRevision(withSeedConnectorParts(*library));
    }
    if (warning)
        *warning = Tr::tr("Your parts library (%1) could not be read: %2. Using the default library for now; "
                      "the file was not changed.")
                       .arg(QDir::toNativeSeparators(userLibraryPath()), error);
    return defaultLibrary();
}

bool saveUserLibrary(const Library &library, QString *error)
{
    const QString path = userLibraryPath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    const QByteArray data = io::serializeLibrary(library);
    if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
        if (error)
            *error = Tr::tr("Could not save the parts library to %1: %2")
                         .arg(QDir::toNativeSeparators(path), file.errorString());
        return false;
    }
    return true;
}

} // namespace tbh::app::libraryStore
