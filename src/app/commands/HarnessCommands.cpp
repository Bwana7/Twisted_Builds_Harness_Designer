// SPDX-License-Identifier: GPL-3.0-or-later
#include "commands/HarnessCommands.h"

#include <QCoreApplication>

namespace tbh::app {

SetHarnessInfoCommand::SetHarnessInfoCommand(HarnessModel *model, HarnessInfo newInfo,
                                             QUndoCommand *parent)
    : QUndoCommand(QCoreApplication::translate("tbh::app::HarnessCommands", "Edit harness properties"),
                   parent)
    , m_model(model)
    , m_old(model->harness().info)
    , m_new(std::move(newInfo))
{
}

void SetHarnessInfoCommand::redo()
{
    m_model->setInfo(m_new);
}

void SetHarnessInfoCommand::undo()
{
    m_model->setInfo(m_old);
}

SetHarnessSettingsCommand::SetHarnessSettingsCommand(HarnessModel *model, Settings newSettings,
                                                     QUndoCommand *parent)
    : QUndoCommand(QCoreApplication::translate("tbh::app::HarnessCommands", "Edit harness settings"),
                   parent)
    , m_model(model)
    , m_old(model->harness().settings)
    , m_new(std::move(newSettings))
{
}

void SetHarnessSettingsCommand::redo()
{
    m_model->setSettings(m_new);
}

void SetHarnessSettingsCommand::undo()
{
    m_model->setSettings(m_old);
}

SetSheetsCommand::SetSheetsCommand(HarnessModel *model, std::vector<SchematicSheet> newSheets,
                                   const QString &text, QUndoCommand *parent)
    : QUndoCommand(text, parent)
    , m_model(model)
    , m_old(model->harness().schematic.sheets)
    , m_new(std::move(newSheets))
{
}

void SetSheetsCommand::redo()
{
    m_model->setSheets(m_new);
}

void SetSheetsCommand::undo()
{
    m_model->setSheets(m_old);
}

SetModulesCommand::SetModulesCommand(HarnessModel *model, std::vector<Module> newModules,
                                     const QString &text, QUndoCommand *parent)
    : QUndoCommand(text, parent)
    , m_model(model)
    , m_old(model->harness().modules)
    , m_new(std::move(newModules))
{
}

void SetModulesCommand::redo()
{
    m_model->setModules(m_new);
}

void SetModulesCommand::undo()
{
    m_model->setModules(m_old);
}

SetComponentsCommand::SetComponentsCommand(HarnessModel *model, std::vector<Component> newComponents,
                                           const QString &text, QUndoCommand *parent)
    : QUndoCommand(text, parent)
    , m_model(model)
    , m_old(model->harness().components)
    , m_new(std::move(newComponents))
{
}

void SetComponentsCommand::redo()
{
    m_model->setComponents(m_new);
}

void SetComponentsCommand::undo()
{
    m_model->setComponents(m_old);
}

} // namespace tbh::app
