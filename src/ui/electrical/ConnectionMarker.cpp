#include "ui/electrical/ConnectionMarker.h"

#include "core/Settings.h"

#include <Graphic3d_ArrayOfSegments.hxx>
#include <Graphic3d_ArrayOfTriangles.hxx>
#include <Graphic3d_AspectFillArea3d.hxx>
#include <Graphic3d_AspectLine3d.hxx>
#include <Graphic3d_AspectText3d.hxx>
#include <Graphic3d_Group.hxx>
#include <Prs3d_Presentation.hxx>
#include <Prs3d_Text.hxx>
#include <Prs3d_TextAspect.hxx>
#include <TCollection_ExtendedString.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::ui {
namespace {

constexpr const char* kNumbers = "ui.pinNumbers";
constexpr int kSides = 10;        // of an arrow's head
constexpr int kRing = 32;         // lines in a ring
constexpr size_t kAllNumbers = 60; // with more pins, only the ends of the rows get their number: the rest is unreadable

double sizeFor(const doc::BuiltConnection& c, const Bnd_Box& around) {
    double size = around.IsVoid() ? 5.0 : std::max(1.0, 0.05 * std::sqrt(around.SquareExtent()));
    for (size_t i = 1; i < c.pins.size(); ++i) { // the closest are next to each other in a row or between two rows
        const double apart = c.pins[i].at.Distance(c.pins[i - 1].at);
        if (apart > 1e-6) {
            size = std::min(size, 0.7 * apart);
        }
    }
    return c.largest > 0.0 ? std::min(size, c.largest) : size;
}

} // namespace

bool pinNumbersShown() { return Settings::global().get<bool>(kNumbers, true); }
void showPinNumbers(bool on) { Settings::global().set(kNumbers, on); }

ConnectionMarker::ConnectionMarker(doc::BuiltConnection connection, const Bnd_Box& around, const Quantity_Color& color, bool numbers)
    : m_connection(std::move(connection)), m_size(sizeFor(m_connection, around)), m_color(color), m_numbers(numbers) {}

void ConnectionMarker::Compute(const Handle(PrsMgr_PresentationManager)&, const Handle(Prs3d_Presentation)& prs, const int mode) {
    if (mode != 0) {
        return;
    }
    const bool clip = m_connection.kind == doc::ConnectionKind::Clip;
    const gp_Ax3& axes = m_connection.axes;
    const gp_Vec x(axes.XDirection()), y(axes.YDirection()), out(axes.Direction());
    const double head = 0.6 * m_size, wide = 0.2 * m_size;
    const double length = std::max(m_connection.straight, m_size);

    std::vector<std::pair<gp_Pnt, gp_Vec>> arrows;
    for (const doc::BuiltPin& pin : m_connection.pins) {
        arrows.emplace_back(pin.at, out);
    }
    if (clip) {
        arrows = {{axes.Location(), out}, {axes.Location(), -out}};
    }
    const auto round = [&](double radius, int i, int of) {
        const double a = 2.0 * std::numbers::pi * i / of;
        return x * (radius * std::cos(a)) + y * (radius * std::sin(a));
    };
    const int count = static_cast<int>(arrows.size());
    Handle(Graphic3d_ArrayOfSegments) lines = new Graphic3d_ArrayOfSegments(2 * (count + kRing));
    Handle(Graphic3d_ArrayOfTriangles) heads = new Graphic3d_ArrayOfTriangles(3 * kSides * count);
    for (const auto& [at, way] : arrows) {
        const gp_Pnt tip = at.Translated(way * length), neck = at.Translated(way * (length - head));
        lines->AddVertex(at);
        lines->AddVertex(neck);
        for (int i = 0; i < kSides; ++i) {
            heads->AddVertex(tip);
            heads->AddVertex(neck.Translated(round(wide, i, kSides)));
            heads->AddVertex(neck.Translated(round(wide, i + 1, kSides)));
        }
    }
    const double ring = clip && m_connection.largest > 0.0 ? 0.5 * m_connection.largest : 0.35 * m_size;
    for (int i = 0; i < kRing; ++i) {
        lines->AddVertex(axes.Location().Translated(round(ring, i, kRing)));
        lines->AddVertex(axes.Location().Translated(round(ring, i + 1, kRing)));
    }
    Handle(Graphic3d_Group) group = prs->NewGroup();
    group->SetGroupPrimitivesAspect(new Graphic3d_AspectLine3d(m_color, Aspect_TOL_SOLID, 1.8f));
    group->AddPrimitiveArray(lines);
    Handle(Graphic3d_AspectFillArea3d) fill = new Graphic3d_AspectFillArea3d();
    fill->SetInteriorStyle(Aspect_IS_SOLID);
    fill->SetShadingModel(Graphic3d_TypeOfShadingModel_Unlit);
    fill->SetInteriorColor(m_color);
    fill->SetFaceCulling(Graphic3d_TypeOfBackfacingModel_DoubleSided);
    group = prs->NewGroup();
    group->SetGroupPrimitivesAspect(fill);
    group->AddPrimitiveArray(heads);

    if (!m_numbers || clip) {
        return;
    }
    const std::vector<doc::BuiltPin>& pins = m_connection.pins;
    const int last = pins.empty() ? 0 : std::ranges::max(pins, {}, &doc::BuiltPin::column).column;
    Handle(Prs3d_TextAspect) text = new Prs3d_TextAspect();
    text->SetColor(m_color);
    text->SetHeight(13.0);
    text->SetHorizontalJustification(Graphic3d_HTA_CENTER);
    text->SetVerticalJustification(Graphic3d_VTA_BOTTOM);
    text->Aspect()->SetFont("Arial");
    group = prs->NewGroup();
    for (const doc::BuiltPin& pin : pins) {
        if (pins.size() <= kAllNumbers || pin.column == 0 || pin.column == last) {
            Prs3d_Text::Draw(group, text, TCollection_ExtendedString(reinterpret_cast<const char16_t*>(pin.number.utf16())),
                             pin.at.Translated(out * (length + 0.15 * m_size)));
        }
    }
}

} // namespace bl::ui
