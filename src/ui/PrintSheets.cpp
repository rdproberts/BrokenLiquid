#include "ui/PrintSheets.h"

#include <QPainter>
#include <QPrinter>

#include <algorithm>

namespace bl::ui {

QPageLayout layoutFor(const drawing::Display& sheet) {
    const bool landscape = sheet.width > sheet.height;
    const QSizeF upright(std::min(sheet.width, sheet.height), std::max(sheet.width, sheet.height));
    QPageLayout layout(QPageSize(upright, QPageSize::Millimeter, QString(), QPageSize::FuzzyMatch),
                       landscape ? QPageLayout::Landscape : QPageLayout::Portrait, QMarginsF());
    layout.setMode(QPageLayout::FullPageMode);
    return layout;
}

bool fitsOn(const drawing::Display& sheet, QSizeF paper) {
    return std::min(sheet.width, sheet.height) <= std::min(paper.width(), paper.height()) + 2.0 &&
           std::max(sheet.width, sheet.height) <= std::max(paper.width(), paper.height()) + 2.0;
}

bool printSheets(QPrinter& printer, int count, const std::function<drawing::Display(int)>& sheet, bool shrink,
                 const drawing::ColorOf& color, const std::function<bool(int)>& done) {
    QPainter painter;
    for (int i = 0; i < count; ++i) {
        const drawing::Display one = sheet(i);
        printer.setPageOrientation(one.width > one.height ? QPageLayout::Landscape : QPageLayout::Portrait);
        if (i == 0 ? !painter.begin(&printer) : !printer.newPage()) {
            return false;
        }
        drawing::paintPage(painter, one, printer.resolution(), printer.pageLayout().fullRect(QPageLayout::Millimeter).size(), shrink, {.color = color});
        if (done && !done(i + 1)) {
            printer.abort();
            return false;
        }
    }
    painter.end();
    return true;
}

} // namespace bl::ui
