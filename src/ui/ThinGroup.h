#pragma once

#include <QCoreApplication>

#include <functional>

namespace bl::doc {
struct ThinParams;
}

namespace bl::ui {

class CommandHost;
class InteractiveCommand;
class LengthField;
class PanelGroup;

// The wall settings shared by Extrude and Revolve, including their cuts.
class ThinGroup {
    Q_DECLARE_TR_FUNCTIONS(ThinGroup)
public:
    void build(CommandHost& host, InteractiveCommand* command, doc::ThinParams& thin,
               const std::function<void()>& preview);
    bool valid(CommandHost& host) const;
    void setThickness(double mm);

private:
    PanelGroup* m_group = nullptr;
    LengthField* m_thickness = nullptr;
};

} // namespace bl::ui
