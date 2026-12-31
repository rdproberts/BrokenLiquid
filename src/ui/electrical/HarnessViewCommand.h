#pragma once
#include <QStringList>
#include <QUuid>
#include <memory>

namespace bl::ui {
class InteractiveCommand;
class CommandHost;
std::unique_ptr<InteractiveCommand> harnessViewCommand(CommandHost& host, QStringList parts, QUuid edit = {});
} // namespace bl::ui
