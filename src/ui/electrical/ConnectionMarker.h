#pragma once

#include "doc/PartModel.h"

#include <AIS_InteractiveObject.hxx>
#include <Bnd_Box.hxx>

namespace bl::ui {

// Whether the numbers of pins are shown beside the arrows (View > Pin Numbers).
bool pinNumbersShown();
void showPinNumbers(bool on);

// A connection point: an arrow at each pin the way its wire leaves, as long as the wire runs straight, with a ring round
// the first pin and the numbers of the pins. A clip: an arrow to both sides and a ring of the thickest bundle it holds.
class ConnectionMarker : public AIS_InteractiveObject {
    DEFINE_STANDARD_RTTI_INLINE(ConnectionMarker, AIS_InteractiveObject)
public:
    // `around` is the model, for the size of a single arrow.
    ConnectionMarker(doc::BuiltConnection connection, const Bnd_Box& around, const Quantity_Color& color, bool numbers);

    static Quantity_Color standardColor() { return Quantity_Color(0.76, 0.24, 0.55, Quantity_TOC_sRGB); }

    bool AcceptDisplayMode(const int mode) const override { return mode == 0; }

private:
    void Compute(const Handle(PrsMgr_PresentationManager)&, const Handle(Prs3d_Presentation)& prs, const int mode) override;
    void ComputeSelection(const Handle(SelectMgr_Selection)&, const int) override {} // never picked

    doc::BuiltConnection m_connection;
    double m_size; // mm: of an arrow's head and what goes with it
    Quantity_Color m_color;
    bool m_numbers;
};

} // namespace bl::ui
