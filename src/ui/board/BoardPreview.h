#pragma once

#include "ui/electrical/SheetCanvas.h"

#include <memory>

namespace bl::ui {

// A made-up board on the canvas, for the demo and the trial.
class BoardPreview final : public SheetCanvas {
public:
    explicit BoardPreview(QWidget* parent);
    ~BoardPreview() override;

    board::Scene& scene();
    board::Look& look();
    QUuid net(int number) const; // of the eight between the connectors
    void addItems();             // airwires and a dimension, on the page over the board

private:
    struct Sample;
    explicit BoardPreview(std::unique_ptr<Sample> sample, QWidget* parent);
    std::unique_ptr<Sample> m_sample;
};

} // namespace bl::ui
