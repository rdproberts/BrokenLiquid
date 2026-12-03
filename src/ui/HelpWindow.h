#pragma once

#include <QString>
#include <QWidget>

#include <functional>
#include <vector>

class QLineEdit;
class QListWidget;
class QTextBrowser;

namespace bl::ui {

// The help that comes with the app: a list of pages written in Markdown, with a search in the page.
class HelpWindow : public QWidget {
    Q_OBJECT
public:
    // Pages are made when they are first shown.
    struct Page {
        QString id; // what links between pages name: [the Python guide](help:python)
        QString title;
        std::function<QString()> markdown;
    };

    HelpWindow(std::vector<Page> pages, QWidget* parent);

    void showPage(const QString& id); // and brings the window to the front

signals:
    void commandRequested(const QString& id); // a link such as [Extrude](command:features.extrude)

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void load(int page);
    void follow(const class QUrl& url);
    void findNext(bool backwards = false);

    std::vector<Page> m_pages;
    QListWidget* m_list = nullptr;
    QTextBrowser* m_text = nullptr;
    QLineEdit* m_find = nullptr;
    int m_shown = -1;
};

// A Markdown file of the app's resources.
QString helpText(const QString& resource);

} // namespace bl::ui
