// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "model/HarnessModel.h"

#include <QUndoCommand>

namespace tbh::app {

// Changes the harness name/description/revision/author/units.
class SetHarnessInfoCommand : public QUndoCommand
{
public:
    SetHarnessInfoCommand(HarnessModel *model, HarnessInfo newInfo, QUndoCommand *parent = nullptr);

    void redo() override;
    void undo() override;

private:
    HarnessModel *m_model;
    HarnessInfo m_old;
    HarnessInfo m_new;
};

// Changes harness settings (allowances, service loop, rounding, waste factors...).
class SetHarnessSettingsCommand : public QUndoCommand
{
public:
    SetHarnessSettingsCommand(HarnessModel *model, Settings newSettings, QUndoCommand *parent = nullptr);

    void redo() override;
    void undo() override;

private:
    HarnessModel *m_model;
    Settings m_old;
    Settings m_new;
};

// Replaces the module list (see Module). Use EditOps::removeModule to delete one, which
// also takes its items out of it.
class SetModulesCommand : public QUndoCommand
{
public:
    SetModulesCommand(HarnessModel *model, std::vector<Module> newModules, const QString &text,
                      QUndoCommand *parent = nullptr);

    void redo() override;
    void undo() override;

private:
    HarnessModel *m_model;
    std::vector<Module> m_old;
    std::vector<Module> m_new;
};

// Replaces the component list (parts added to the vehicle, Harness::components).
class SetComponentsCommand : public QUndoCommand
{
public:
    SetComponentsCommand(HarnessModel *model, std::vector<Component> newComponents, const QString &text,
                         QUndoCommand *parent = nullptr);

    void redo() override;
    void undo() override;

private:
    HarnessModel *m_model;
    std::vector<Component> m_old;
    std::vector<Component> m_new;
};

// Replaces the schematic sheet list. Use the sheet builders in EditOps, which keep items
// on their sheets when the list changes.
class SetSheetsCommand : public QUndoCommand
{
public:
    SetSheetsCommand(HarnessModel *model, std::vector<SchematicSheet> newSheets, const QString &text,
                     QUndoCommand *parent = nullptr);

    void redo() override;
    void undo() override;

private:
    HarnessModel *m_model;
    std::vector<SchematicSheet> m_old;
    std::vector<SchematicSheet> m_new;
};

} // namespace tbh::app
