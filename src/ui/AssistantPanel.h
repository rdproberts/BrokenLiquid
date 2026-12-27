#pragma once

#include <QDockWidget>

#include <functional>
#include <memory>

namespace bl::ui {

class MainWindow;

class AssistantPanel : public QDockWidget {
public:
    AssistantPanel(MainWindow& window, std::function<void()> options);
    ~AssistantPanel() override;
    void refresh();
    void ask(const QString& text); // sends it, as if written here
    void demo();

private:
    bool eventFilter(QObject* target, QEvent* event) override;
    struct Data;
    std::unique_ptr<Data> m;
};

} // namespace bl::ui
