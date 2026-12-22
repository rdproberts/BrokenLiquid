// Drawings (PLAN.md 6.9): the model and its file, annotations and what they measure, Auto Dimension,
// Auto Drawing and what comes out (PDF, SVG, DXF, PNG).

#include "assembly/AssemblyFile.h"
#include "assembly/AssemblyRebuild.h"
#include "bench/BenchAssemblies.h"
#include "doc/Autosave.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "drawing/Annotations.h"
#include "drawing/Arrange.h"
#include "drawing/AutoDimension.h"
#include "drawing/AutoDrawing.h"
#include "drawing/DrawingDocument.h"
#include "drawing/DrawingFile.h"
#include "drawing/DrawingRebuild.h"
#include "drawing/Output.h"
#include "sketch/Geometry.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPainter>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <set>

using namespace bl;
using namespace bl::drawing;

namespace {

// Texts in pictures and PDFs need the platform's fonts.
void needFonts() {
    if (!QCoreApplication::instance()) {
        static int argc = 1;
        static char name[] = "bl_tests";
        static char* argv[] = {name, nullptr};
        static auto* app = new QGuiApplication(argc, argv);
        (void)app;
    }
}

DrawingModel newDrawing(DraftingStandard standard = DraftingStandard::Iso) {
    DrawingModel m;
    m.standard = standard;
    m.firstAngle = standard == DraftingStandard::Iso;
    m.sheets.front().name = QStringLiteral("Sheet1");
    return m;
}

QString benchPart(const char* name) { return QStringLiteral(BL_BENCH_PARTS "/%1.blpart").arg(QLatin1String(name)); }

// A part made of one sketch on the front plane extruded by `depth`.
doc::PartModel extrudedPart(const std::function<void(sketch::Sketch&)>& draw, double depth) {
    doc::PartModel m;
    doc::SketchFeature s;
    s.name = s.planeName = QStringLiteral("Sketch1");
    s.plane = gp_Ax3(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
    draw(s.sketch);
    doc::Feature entry;
    entry.id = s.id;
    entry.type = doc::FeatureType::Sketch;
    m.features.push_back(entry);
    doc::Feature extrude;
    extrude.type = doc::FeatureType::Extrude;
    extrude.name = QStringLiteral("Extrude1");
    extrude.body = QUuid::createUuid();
    extrude.extrude.sketch = s.id;
    extrude.extrude.depth = depth;
    m.features.push_back(extrude);
    m.sketches.push_back(std::move(s));
    return m;
}

// A `width` x 40 x 10 plate with a hole of 10 mm through it at (20, 15).
doc::PartModel plate(double width = 60.0, bool hole = true) {
    return extrudedPart(
        [&](sketch::Sketch& s) {
            sketch::addRectangle(s, P2{0, 0}, P2{width, 40});
            if (hole) {
                s.addCircle(20, 15, 5);
            }
        },
        10.0);
}

// Saves `part` at `path`, keeping the ids of an earlier version so that names stay.
void save(doc::PartModel part, const QString& path) {
    if (QFileInfo::exists(path)) {
        const doc::LoadedPart before = doc::loadPart(path);
        part.fileId = before.model.fileId;
        for (size_t i = 0; i < part.features.size() && i < before.model.features.size(); ++i) {
            const QUuid id = before.model.features[i].id;
            if (part.features[i].type == doc::FeatureType::Sketch) {
                for (doc::SketchFeature& s : part.sketches) {
                    s.id = s.id == part.features[i].id ? id : s.id;
                }
            }
            for (doc::Feature& f : part.features) {
                f.extrude.sketch = f.extrude.sketch == part.features[i].id ? id : f.extrude.sketch;
            }
            part.features[i].id = id;
            part.features[i].body = before.model.features[i].body;
        }
    }
    doc::rebuild(part);
    QString error;
    ASSERT_TRUE(doc::savePart(part, path, &error)) << error.toStdString();
    // The cache goes by the time of the file.
    QFile f(path);
    ASSERT_TRUE(f.open(QIODevice::ReadWrite));
    static int later = 0;
    f.setFileTime(QDateTime::currentDateTime().addSecs(++later), QFileDevice::FileModificationTime);
}

View frontView(const QString& file, P2 at = {100, 150}) {
    View v;
    v.file = file;
    v.at = at;
    return v;
}

// The drawn line of the view that `test` likes best (the first); -1: none.
int lineWhere(const View& view, const std::function<bool(const ViewLine&)>& test) {
    const std::vector<ViewLine>& lines = view.projection->lines;
    const auto it = std::find_if(lines.begin(), lines.end(), test);
    return it == lines.end() ? -1 : static_cast<int>(it - lines.begin());
}
Anchor uprightAt(const View& view, double x) {
    const int i = lineWhere(view, [x](const ViewLine& l) {
        return !l.hidden() && l.curve.type == Curve2::Type::Line && std::abs(l.curve.a.x - x) < 1e-6 && std::abs(l.curve.b.x - x) < 1e-6;
    });
    return i < 0 ? Anchor{} : anchorFor(view, i).value_or(Anchor{});
}
Anchor circleOf(const View& view, double radius) {
    const int i = lineWhere(view, [radius](const ViewLine& l) {
        return !l.hidden() && l.curve.type == Curve2::Type::Arc && std::abs(l.curve.radius - radius) < 1e-6;
    });
    return i < 0 ? Anchor{} : anchorFor(view, i).value_or(Anchor{});
}

Annotation dimension(const View& view, DimensionType type, Anchor a, Anchor b = {}, P2 place = {0, -30}) {
    Annotation n;
    n.type = AnnotationType::Dimension;
    n.dimension = type;
    n.view = view.id;
    n.anchors = {std::move(a), std::move(b)};
    n.place = place;
    return n;
}

QStringList textsOf(const DrawingModel& m, const Sheet& sheet) {
    QStringList out;
    for (const Annotation& n : sheet.annotations) {
        if (n.type != AnnotationType::CentreMark && n.type != AnnotationType::Centreline) {
            out << textOf(m, sheet, n);
        }
    }
    out.sort();
    return out;
}

// What makes a sheet hard to read: texts on one another, on the model's lines or off the sheet.
QStringList troubles(const DrawingModel& m, const Sheet& sheet) {
    QStringList out;
    const SheetFormat format = formatOf(m, sheet);
    std::vector<std::pair<Box2, QString>> texts;
    std::vector<std::pair<P2, P2>> lines;
    for (const View& v : sheet.views) {
        for (const Item& item : itemsOf(m, sheet, v)) {
            if (const Label* l = std::get_if<Label>(&item.shape)) {
                texts.emplace_back(item.box(), l->text);
            } else if (const Curve2* c = std::get_if<Curve2>(&item.shape); c && item.layer == Layer::Visible) {
                const std::vector<P2> points = c->tessellate(0.2);
                for (size_t i = 1; i < points.size(); ++i) {
                    lines.emplace_back(points[i - 1], points[i]);
                }
            }
        }
    }
    for (const Annotation& n : sheet.annotations) {
        for (const Item& item : itemsOf(m, sheet, n)) {
            if (const Label* l = std::get_if<Label>(&item.shape)) {
                texts.emplace_back(item.box(), l->text);
            }
        }
    }
    for (size_t i = 0; i < texts.size(); ++i) {
        const Box2& box = texts[i].first;
        if (!format.area.contains(box)) {
            out << texts[i].second + QStringLiteral(" is off the sheet");
        }
        if (format.title.overlaps(box)) {
            out << texts[i].second + QStringLiteral(" is on the title block");
        }
        for (size_t j = i + 1; j < texts.size(); ++j) {
            if (box.overlaps(texts[j].first, -0.2)) {
                out << texts[i].second + QStringLiteral(" is on ") + texts[j].second;
            }
        }
        const Box2 inner = box.grown(-0.3);
        for (const auto& [a, b] : lines) {
            bool through = false;
            for (int s = 0; s <= 40 && !through; ++s) {
                through = inner.contains(a + (b - a) * (s / 40.0));
            }
            if (through) {
                out << texts[i].second + QStringLiteral(" is on a line of the model");
                break;
            }
        }
    }
    return out;
}

} // namespace

// --- The model and its file -----------------------------------------------------------------------------------------

TEST(Drawing, ScalesAsText) {
    EXPECT_EQ(scaleText(0.5), QStringLiteral("1:2"));
    EXPECT_EQ(scaleText(5.0), QStringLiteral("5:1"));
    EXPECT_NEAR(*scaleFrom(QStringLiteral("1:2.5")), 0.4, 1e-12);
    EXPECT_NEAR(*scaleFrom(QStringLiteral(" 1/4 ")), 0.25, 1e-12);
    EXPECT_NEAR(*scaleFrom(QStringLiteral("2")), 2.0, 1e-12);
    EXPECT_FALSE(scaleFrom(QStringLiteral("a:2")));
    EXPECT_FALSE(scaleFrom(QStringLiteral("0:1")));
}

TEST(Drawing, FileKeepsEverything) {
    QTemporaryDir dir;
    const QString part = dir.filePath(QStringLiteral("plate.blpart")), file = dir.filePath(QStringLiteral("plate.bldraw"));
    save(plate(), part);
    assembly::PartCache cache;
    DrawingModel m = newDrawing(DraftingStandard::Ansi);
    ASSERT_TRUE(autoDrawing(m, m.sheets.front(), part, cache));
    m.properties.push_back({QStringLiteral("DrawnBy"), QStringLiteral("Somebody")});
    Sheet second;
    second.name = QStringLiteral("Sheet2");
    second.portrait = true;
    second.paper = Paper::AnsiC;
    Annotation table;
    table.type = AnnotationType::Table;
    table.bom = false;
    table.cells = {{QStringLiteral("Rev"), QStringLiteral("Date")}, {QStringLiteral("A"), QStringLiteral("2026-01-01")}};
    table.place = {20, 200};
    second.annotations.push_back(table);
    Annotation frame;
    frame.type = AnnotationType::Sketch;
    frame.curves = {Curve2::line({10, 10}, {40, 10}), Curve2::circle({25, 25}, 5), Curve2::polyline({{0, 0}, {5, 5}, {9, 2}})};
    frame.style = SketchStyle::Dashed;
    second.annotations.push_back(frame);
    m.sheets.push_back(second);
    m.sheetCount = 2;
    QString error;
    ASSERT_TRUE(saveDrawing(m, file, &error)) << error.toStdString();
    EXPECT_TRUE(isDrawingFile(file));

    LoadedDrawing loaded = loadDrawing(file);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_TRUE(sameInput(loaded.model, m));
    rebuild(loaded.model, cache, dir.path());
    EXPECT_EQ(textsOf(loaded.model, loaded.model.sheets[0]), textsOf(m, m.sheets[0]));
    EXPECT_EQ(svgOf(displayOf(loaded.model, loaded.model.sheets[0])), svgOf(displayOf(m, m.sheets[0])));
    for (const Annotation& n : loaded.model.sheets[0].annotations) {
        EXPECT_EQ(n.state, AnnotationState::Ok) << n.message.toStdString();
    }
}

TEST(Drawing, SketchesOnAViewMoveAndScaleWithIt) {
    QTemporaryDir dir;
    const QString part = dir.filePath(QStringLiteral("plate.blpart"));
    save(plate(), part);
    assembly::PartCache cache;
    DrawingModel m = newDrawing();
    Sheet& s = m.sheets.front();
    View v;
    v.file = part;
    v.at = {100, 100};
    v.scale = 2.0;
    const QUuid view = addView(m, s, v);
    Annotation n;
    n.type = AnnotationType::Sketch;
    n.view = view;
    n.curves = {Curve2::line({0, 0}, {10, 0})};
    n.place = {0, 5}; // moved by hand
    s.annotations.push_back(n);
    rebuild(m, cache);
    const std::vector<Item> items = itemsOf(m, s, s.annotations.front());
    ASSERT_EQ(items.size(), 1u);
    EXPECT_EQ(items[0].layer, Layer::Visible);
    const Curve2& line = std::get<Curve2>(items[0].shape);
    EXPECT_NEAR(line.a.x, 100.0, 1e-9);
    EXPECT_NEAR(line.a.y, 105.0, 1e-9);
    EXPECT_NEAR(line.b.x, 120.0, 1e-9);
    removeItems(m, {view});
    EXPECT_TRUE(s.annotations.empty());
}

TEST(Drawing, ShowsTheLastLinesWhenTheModelIsGoneAndFindsMovedOnes) {
    QTemporaryDir dir;
    const QString part = dir.filePath(QStringLiteral("plate.blpart")), file = dir.filePath(QStringLiteral("plate.bldraw"));
    save(plate(), part);
    assembly::PartCache cache;
    DrawingModel m = newDrawing();
    ASSERT_TRUE(autoDrawing(m, m.sheets.front(), part, cache));
    ASSERT_TRUE(saveDrawing(m, file));
    const QStringList texts = textsOf(m, m.sheets.front());

    ASSERT_TRUE(QDir(dir.path()).mkpath(QStringLiteral("sub")));
    const QString moved = dir.filePath(QStringLiteral("sub/plate.blpart")), renamed = dir.filePath(QStringLiteral("sub/other name.blpart"));
    // Moved, it is the same file; under another name it may be a copy, so the view says what it shows.
    for (const auto& [from, to, state] : {std::tuple{part, moved, ViewState::Ok}, std::tuple{moved, renamed, ViewState::Warning}}) {
        ASSERT_TRUE(QFile::rename(from, to));
        LoadedDrawing loaded = loadDrawing(file);
        ASSERT_TRUE(loaded.ok);
        assembly::PartCache fresh;
        rebuild(loaded.model, fresh, dir.path());
        const View& view = loaded.model.sheets[0].views[0];
        EXPECT_EQ(view.state, state) << view.message.toStdString();
        EXPECT_EQ(QFileInfo(view.file), QFileInfo(to));
    }
    ASSERT_TRUE(QFile::remove(renamed));
    LoadedDrawing loaded = loadDrawing(file);
    ASSERT_TRUE(loaded.ok);
    assembly::PartCache fresh;
    rebuild(loaded.model, fresh, dir.path());
    const Sheet& s = loaded.model.sheets[0];
    EXPECT_EQ(s.views[0].state, ViewState::Missing);
    for (size_t i = 0; i < s.views.size(); ++i) {
        ASSERT_TRUE(s.views[i].projection);
        EXPECT_EQ(s.views[i].projection->lines.size(), m.sheets[0].views[i].projection->lines.size());
    }
    EXPECT_EQ(textsOf(loaded.model, s), texts);
}

TEST(Drawing, DamagedFilesAreRefusedWithAReason) {
    QTemporaryDir dir;
    const QString file = dir.filePath(QStringLiteral("a.bldraw"));
    QFile f(file);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write("not a drawing");
    f.close();
    const LoadedDrawing loaded = loadDrawing(file);
    EXPECT_FALSE(loaded.ok);
    EXPECT_FALSE(loaded.error.isEmpty());
    const LoadedDrawing part = loadDrawing(benchPart("swept-tube"));
    EXPECT_FALSE(part.ok);
    EXPECT_FALSE(part.error.isEmpty());
}

TEST(Drawing, TemplatesKeepTheFormatAndLeaveOutTheDrawing) {
    DrawingModel m = newDrawing();
    Sheet& s = m.sheets.front();
    s.paper = Paper::A2;
    s.format = standardFormat(DraftingStandard::Iso, s.width(), s.height());
    s.format->texts.push_back({{30, 30}, QStringLiteral("OUR COMPANY"), 5.0, TextAlign::Left, 0.0});
    m.properties = {{QStringLiteral("Company"), QStringLiteral("Ours")}, {QStringLiteral("Title"), QStringLiteral("One part")}};
    addView(m, s, frontView(benchPart("swept-tube")));
    const DrawingModel fresh = fromTemplate(templateOf(m));
    ASSERT_EQ(fresh.sheets.size(), 1u);
    EXPECT_TRUE(fresh.sheets[0].views.empty());
    EXPECT_EQ(fresh.sheets[0].paper, Paper::A2);
    ASSERT_TRUE(fresh.sheets[0].format);
    EXPECT_EQ(fresh.sheets[0].format->texts.back().text, QStringLiteral("OUR COMPANY"));
    EXPECT_NE(fresh.fileId, m.fileId);
    const auto has = [&fresh](const char* name) {
        return std::any_of(fresh.properties.begin(), fresh.properties.end(),
                           [name](const doc::CustomProperty& p) { return p.name == QLatin1String(name); });
    };
    EXPECT_TRUE(has("Company"));
    EXPECT_FALSE(has("Title"));
}

TEST(Drawing, TitleBlockFields) {
    assembly::PartCache cache;
    DrawingModel m = newDrawing();
    Sheet& s = m.sheets.front();
    s.scale = 0.5;
    addView(m, s, frontView(benchPart("l-bracket-with-holes-and-fillets")));
    rebuild(m, cache);
    const auto field = [&](const char* text) { return withFields(QLatin1String(text), m, s, QStringLiteral("bracket")); };
    EXPECT_EQ(field("{Title}"), QStringLiteral("l-bracket-with-holes-and-fillets"));
    EXPECT_EQ(field("Scale {Scale}, sheet {Sheet} of {Sheets}, {Size}"), QStringLiteral("Scale 1:2, sheet 1 of 1, A3"));
    EXPECT_EQ(field("{FileName}{Nonsense}"), QStringLiteral("bracket"));
    EXPECT_EQ(field("{Nothing1.Radius}"), QStringLiteral("?"));
    m.properties.push_back({QStringLiteral("Title"), QStringLiteral("Bracket, left")});
    EXPECT_EQ(field("{Title}"), QStringLiteral("Bracket, left"));
}

// --- Views ------------------------------------------------------------------------------------------------------------

TEST(Drawing, ProjectedViewsFollowTheStandardAndStayInLine) {
    assembly::PartCache cache;
    for (const bool firstAngle : {true, false}) {
        DrawingModel m = newDrawing(firstAngle ? DraftingStandard::Iso : DraftingStandard::Ansi);
        Sheet& s = m.sheets.front();
        const QUuid front = addView(m, s, frontView(benchPart("l-bracket-with-holes-and-fillets"), {100, 150}));
        View right;
        right.kind = ViewKind::Projected;
        right.parent = front;
        right.side = Side::Right;
        right.at = {220, 10};
        const QUuid beside = addView(m, s, right);
        right.id = QUuid::createUuid();
        right.side = Side::Below;
        right.at = {10, 60};
        const QUuid below = addView(m, s, right);
        rebuild(m, cache);
        EXPECT_NEAR(s.view(beside)->axes.normal.X(), firstAngle ? -1.0 : 1.0, 1e-12);
        EXPECT_NEAR(s.view(below)->axes.normal.Y(), firstAngle ? 1.0 : -1.0, 1e-12);
        EXPECT_NEAR(s.view(beside)->at.y, 150.0, 1e-9);
        EXPECT_NEAR(s.view(below)->at.x, 100.0, 1e-9);
        EXPECT_NEAR(s.view(beside)->box().y0, s.view(front)->box().y0, 1e-6);
        EXPECT_NEAR(s.view(below)->box().x1, s.view(front)->box().x1, 1e-6);
        // Views go with the one they were made from.
        EXPECT_EQ(removeItems(m, {front}), 3);
        EXPECT_TRUE(s.views.empty());
    }
}

TEST(Drawing, SectionAndDetailViews) {
    QTemporaryDir dir;
    const QString part = dir.filePath(QStringLiteral("plate.blpart"));
    save(plate(), part);
    assembly::PartCache cache;
    DrawingModel m = newDrawing();
    Sheet& s = m.sheets.front();
    const QUuid front = addView(m, s, frontView(part));
    View cut;
    cut.kind = ViewKind::Section;
    cut.parent = front;
    cut.from = {0, 15};
    cut.to = {60, 15};
    cut.label = nextLabel(m);
    cut.at = {100, 60};
    const QUuid section = addView(m, s, cut);
    View part2;
    part2.kind = ViewKind::Detail;
    part2.parent = front;
    part2.center = {20, 15};
    part2.radius = 8;
    part2.label = nextLabel(m);
    part2.at = {250, 150};
    const QUuid detail = addView(m, s, part2);
    rebuild(m, cache);
    EXPECT_EQ(s.view(section)->label, QStringLiteral("A"));
    EXPECT_EQ(s.view(detail)->label, QStringLiteral("B"));
    const View& v = *s.view(section);
    ASSERT_EQ(v.projection->cuts.size(), 2u) << "the plate on both sides of the hole";
    EXPECT_NEAR(v.box().width(), 60.0, 1e-6);
    EXPECT_NEAR(v.box().height(), 10.0, 1e-6);
    EXPECT_NEAR(s.view(detail)->drawnScale, 2.0, 1e-12);
    const auto hatch = [&](const View& view) {
        const std::vector<Item> items = itemsOf(m, s, view);
        return std::count_if(items.begin(), items.end(), [](const Item& i) { return i.layer == Layer::Hatch; });
    };
    EXPECT_GT(hatch(v), 10);
    EXPECT_EQ(hatch(*s.view(front)), 0);
    // The detail shows nothing outside its circle.
    for (const Item& i : itemsOf(m, s, *s.view(detail))) {
        if (i.layer == Layer::Visible) {
            const Box2 b = i.box();
            for (const P2 p : {P2{b.x0, b.y0}, P2{b.x1, b.y1}}) {
                EXPECT_LT(std::abs(p.x - 250.0), 16.0 + 1e-6);
                EXPECT_LT(std::abs(p.y - 150.0), 16.0 + 1e-6);
            }
        }
    }
}

// --- Annotations ------------------------------------------------------------------------------------------------------

TEST(Configuration, DrawingKeepsDimensionOrReportsSuppression) {
    QTemporaryDir dir;
    const QString file = dir.filePath("plate.blpart");
    auto model = plate();
    model.configurations.push_back({"Deep", {{"Extrude1.Depth", "20mm"}}});
    model.configurations.push_back({"Off", {{"suppress:Extrude1", "true"}}});
    save(model, file);
    assembly::PartCache cache;
    auto m = newDrawing();
    auto& sheet = m.sheets.front();
    addView(m, sheet, frontView(file));
    rebuild(m, cache, dir.path());
    auto& v = sheet.views.front();
    sheet.annotations.push_back(dimension(v, DimensionType::Diameter, circleOf(v, 5)));
    v.configuration = "Deep";
    rebuild(m, cache, dir.path());
    ASSERT_TRUE(v.part);
    EXPECT_DOUBLE_EQ(v.part->features.back().extrude.depth, 20);
    EXPECT_EQ(sheet.annotations.front().state, AnnotationState::Ok);
    EXPECT_EQ(textsOf(m, sheet), QStringList{"Ø10"});
    const auto path = dir.filePath("variants.bldraw");
    ASSERT_TRUE(saveDrawing(m, path));
    auto loaded = loadDrawing(path);
    ASSERT_TRUE(loaded.ok);
    EXPECT_EQ(loaded.model.sheets.front().views.front().configuration, "Deep");
    v.configuration = "Off";
    rebuild(m, cache, dir.path());
    EXPECT_EQ(sheet.annotations.front().state, AnnotationState::Dangling);
    EXPECT_FALSE(sheet.annotations.front().message.isEmpty());
    v.configuration.clear();
    rebuild(m, cache, dir.path());
    EXPECT_EQ(sheet.annotations.front().state, AnnotationState::Ok);
}

TEST(Drawing, DimensionsFollowTheModelAndDangleWhenItIsGone) {
    QTemporaryDir dir;
    const QString part = dir.filePath(QStringLiteral("plate.blpart"));
    save(plate(60.0), part);
    assembly::PartCache cache;
    DrawingDocument d(QStringLiteral("Drawing1"), newDrawing(), cache);
    ASSERT_TRUE(d.transact(QStringLiteral("Model View"), [&](DrawingModel& m) {
        m.sheets.front().scale = 2.0;
        addView(m, m.sheets.front(), frontView(part));
        return true;
    }));
    const View view = d.sheet().views.front();
    ASSERT_TRUE(d.transact(QStringLiteral("Dimension"), [&](DrawingModel& m) {
        std::vector<Annotation>& out = m.sheets.front().annotations;
        out.push_back(dimension(view, DimensionType::Horizontal, uprightAt(view, 0), uprightAt(view, 60)));
        out.push_back(dimension(view, DimensionType::Diameter, circleOf(view, 5)));
        out.push_back(dimension(view, DimensionType::Horizontal, uprightAt(view, 0), circleOf(view, 5)));
        return true;
    }));
    EXPECT_EQ(textsOf(d.model(), d.sheet()), (QStringList{QStringLiteral("20"), QStringLiteral("60"), QStringLiteral("Ø10")}));
    // The sheet's scale does not change what is measured.
    save(plate(75.0), part);
    d.reloadModels();
    EXPECT_EQ(textsOf(d.model(), d.sheet()), (QStringList{QStringLiteral("20"), QStringLiteral("75"), QStringLiteral("Ø10")}));
    save(plate(75.0, false), part);
    d.reloadModels();
    EXPECT_EQ(d.sheet().annotations[0].state, AnnotationState::Ok);
    EXPECT_EQ(d.sheet().annotations[1].state, AnnotationState::Dangling);
    EXPECT_EQ(d.sheet().annotations[2].state, AnnotationState::Dangling);
    EXPECT_FALSE(d.sheet().annotations[1].message.isEmpty());
    save(plate(75.0), part);
    d.reloadModels();
    EXPECT_EQ(d.sheet().annotations[1].state, AnnotationState::Ok);
}

TEST(Drawing, DimensionTypesAndTolerances) {
    assembly::PartCache cache;
    DrawingModel m = newDrawing();
    Sheet& s = m.sheets.front();
    const QUuid id = addView(m, s, frontView(benchPart("flanged-shaft-revolved-with-chamfers")));
    rebuild(m, cache);
    const View& v = *s.view(id);
    const int shaft = lineWhere(v, [](const ViewLine& l) {
        return !l.face.IsNull() && l.curve.type == Curve2::Type::Line && std::abs(l.curve.a.y - 10.0) < 1e-3 && l.curve.length() > 50.0;
    });
    ASSERT_GE(shaft, 0);
    const Anchor outline = *anchorFor(v, shaft);
    EXPECT_EQ(outline.kind, Anchor::Kind::Face);
    EXPECT_EQ(dimensionFor(v, outline, nullptr, {100, 0}), DimensionType::Diameter);
    const int chamfer = lineWhere(v, [](const ViewLine& l) {
        return !l.face.IsNull() && l.curve.type == Curve2::Type::Line && std::abs(l.curve.length() - 2.0 * std::sqrt(2.0)) < 1e-3;
    });
    ASSERT_GE(chamfer, 0);
    s.annotations.push_back(dimension(v, DimensionType::Diameter, outline));
    s.annotations.push_back(dimension(v, DimensionType::Chamfer, *anchorFor(v, chamfer)));
    refresh(m);
    EXPECT_EQ(textOf(m, s, s.annotations[0]), QStringLiteral("Ø20"));
    EXPECT_EQ(textOf(m, s, s.annotations[1]), QStringLiteral("2 × 45°"));
    Annotation& n = s.annotations[0];
    n.tolerance = {Tolerance::Kind::Symmetric, 0.1, 0.0};
    EXPECT_EQ(textOf(m, s, n), QStringLiteral("Ø20 ±0.1"));
    n.tolerance = {Tolerance::Kind::Deviation, 0.2, -0.1};
    EXPECT_EQ(textOf(m, s, n), QStringLiteral("Ø20 +0.2/-0.1"));
    n.tolerance = {Tolerance::Kind::Limits, 0.2, -0.1};
    EXPECT_EQ(textOf(m, s, n), QStringLiteral("Ø 20.2/19.9"));
    n.tolerance = {Tolerance::Kind::Reference, 0.0, 0.0};
    EXPECT_EQ(textOf(m, s, n), QStringLiteral("(Ø20)"));
    n.tolerance = {};
    n.text = QStringLiteral("<DIM> h6");
    EXPECT_EQ(textOf(m, s, n), QStringLiteral("Ø20 h6"));
    n.text.clear();
    m.units.system = UnitSystem::Inch;
    m.units.decimals = 3;
    EXPECT_EQ(textOf(m, s, n), QStringLiteral("Ø.787"));
}

TEST(Drawing, UndoRedoAndDragging) {
    QTemporaryDir dir;
    const QString part = dir.filePath(QStringLiteral("plate.blpart"));
    save(plate(), part);
    assembly::PartCache cache;
    DrawingDocument d(QStringLiteral("Drawing1"), newDrawing(), cache);
    EXPECT_TRUE(d.isPristine());
    EXPECT_TRUE(d.transact(QStringLiteral("Auto Drawing"),
                           [&](DrawingModel& m) { return autoDrawing(m, m.sheets.front(), part, d.cache()); }));
    EXPECT_EQ(d.undoLabel(), QStringLiteral("Auto Drawing"));
    const QUuid front = d.sheet().views.front().id;
    const P2 before = d.sheet().views.front().at;
    const QByteArray svg = svgOf(displayOf(d.model(), d.sheet()));
    for (const double by : {5.0, 12.0}) {
        d.preview([&](DrawingModel& m) { m.sheets.front().view(front)->at.x += by; });
        EXPECT_NEAR(d.sheet().views.front().at.x, before.x + by, 1e-12);
    }
    EXPECT_NEAR(d.committed().sheets.front().views.front().at.x, before.x, 1e-12);
    d.endPreview(QStringLiteral("Move View"));
    EXPECT_NEAR(d.sheet().views.front().at.x, before.x + 12.0, 1e-12);
    EXPECT_NEAR(d.sheet().views[1].at.x, before.x + 12.0, 1e-9) << "the view below stays in line";
    d.preview([&](DrawingModel& m) { m.sheets.front().view(front)->at.y -= 5.0; });
    d.cancelPreview();
    EXPECT_NEAR(d.sheet().views.front().at.y, before.y, 1e-12);
    d.undo();
    EXPECT_EQ(svgOf(displayOf(d.model(), d.sheet())), svg);
    d.undo();
    EXPECT_TRUE(d.sheet().views.empty());
    d.redo();
    EXPECT_EQ(svgOf(displayOf(d.model(), d.sheet())), svg);
    EXPECT_FALSE(d.transact(QStringLiteral("Nothing"), [](DrawingModel&) { return true; }));
}

TEST(Drawing, HoleCalloutsSayWhatTheHoleIs) {
    assembly::PartCache cache;
    DrawingModel m = newDrawing();
    ASSERT_TRUE(autoDrawing(m, m.sheets.front(), benchPart("counterbore-and-countersink-holes"), cache));
    const QStringList texts = textsOf(m, m.sheets.front());
    EXPECT_TRUE(texts.contains(QStringLiteral("2× Ø6.6 THRU, ⌴ Ø11 ↧ 6.4"))) << texts.join(QStringLiteral(" | ")).toStdString();
    EXPECT_TRUE(texts.contains(QStringLiteral("2× Ø6.6 THRU, ⌵ Ø13.7 × 100°"))) << texts.join(QStringLiteral(" | ")).toStdString();
}

TEST(Drawing, NotesWithValuesOfTheModel) {
    assembly::PartCache cache;
    DrawingModel m = newDrawing();
    Sheet& s = m.sheets.front();
    ASSERT_TRUE(autoDrawing(m, s, benchPart("shelled-enclosure-with-draft-and-bosses"), cache));
    const auto note = std::find_if(s.annotations.begin(), s.annotations.end(),
                                   [](const Annotation& n) { return n.type == AnnotationType::Note; });
    ASSERT_NE(note, s.annotations.end());
    EXPECT_TRUE(note->text.contains(QLatin1Char('{')));
    EXPECT_EQ(textOf(m, s, *note), QStringLiteral("WALL THICKNESS 2\nDRAFT 3°"));
    note->text = QStringLiteral("R{Gone1.Radius}");
    refresh(m);
    EXPECT_EQ(note->state, AnnotationState::Warning);
    EXPECT_EQ(textOf(m, s, *note), QStringLiteral("R?"));
}

// --- Auto Dimension and Auto Drawing ----------------------------------------------------------------------------------------

TEST(Drawing, AutoDimensionAddsOnlyWhatIsMissing) {
    QTemporaryDir dir;
    const QString part = dir.filePath(QStringLiteral("plate.blpart"));
    save(plate(), part);
    assembly::PartCache cache;
    DrawingModel m = newDrawing();
    Sheet& s = m.sheets.front();
    ASSERT_TRUE(threeViews(m, s, part, cache));
    ASSERT_EQ(s.views.size(), 3u);
    EXPECT_TRUE(s.annotations.empty());
    EXPECT_FALSE(checkDimensions(m, s).complete());
    const View& v = s.views.front();
    s.annotations.push_back(dimension(v, DimensionType::Diameter, circleOf(v, 5), {}, {30, 30}));
    s.annotations.push_back(dimension(v, DimensionType::Horizontal, uprightAt(v, 0), uprightAt(v, 60)));
    refresh(m);
    autoDimension(m, s);
    EXPECT_TRUE(checkDimensions(m, s).complete()) << checkDimensions(m, s).missing.join(QStringLiteral("; ")).toStdString();
    EXPECT_EQ(textsOf(m, s), (QStringList{QStringLiteral("10"), QStringLiteral("15"), QStringLiteral("20"), QStringLiteral("40"),
                                          QStringLiteral("60"), QStringLiteral("Ø10")}));
    EXPECT_TRUE(autoDimension(m, s).empty()) << "a second time there is nothing left to add";
    // What was deleted comes back.
    ASSERT_EQ(removeItems(m, {s.annotations.front().id}), 1);
    refresh(m);
    EXPECT_FALSE(checkDimensions(m, s).complete());
    EXPECT_FALSE(autoDimension(m, s).empty());
    EXPECT_TRUE(checkDimensions(m, s).complete());
}

// The dimensions a drawing of each benchmark part must have (PLAN.md 12, Phase 5: at least 8 of the 10
// need no manual change). Checked by hand against the parts.
TEST(Drawing, AutoDrawingOfTheBenchmarkParts) {
    const std::map<QString, QStringList> expected{
        {QStringLiteral("counterbore-and-countersink-holes"),
         {QStringLiteral("10"), QStringLiteral("10"), QStringLiteral("15"), QStringLiteral("15"), QStringLiteral("25"),
          QStringLiteral("2× Ø6.6 THRU, ⌴ Ø11 ↧ 6.4"), QStringLiteral("2× Ø6.6 THRU, ⌵ Ø13.7 × 100°"), QStringLiteral("40"),
          QStringLiteral("80")}},
        {QStringLiteral("flange-with-circular-hole-pattern"),
         {QStringLiteral("10"), QStringLiteral("8× Ø8 THRU"), QStringLiteral("Ø100"), QStringLiteral("Ø30"), QStringLiteral("Ø70")}},
        {QStringLiteral("flanged-shaft-revolved-with-chamfers"),
         {QStringLiteral("3× 2 × 45°"), QStringLiteral("8"), QStringLiteral("80"), QStringLiteral("Ø20"), QStringLiteral("Ø60")}},
        {QStringLiteral("imported-step-part-with-added-features"),
         {QStringLiteral("20"), QStringLiteral("20"), QStringLiteral("30"), QStringLiteral("40"), QStringLiteral("4× R5"),
          QStringLiteral("60"), QStringLiteral("Ø10")}},
        {QStringLiteral("l-bracket-with-holes-and-fillets"),
         {QStringLiteral("10"), QStringLiteral("10"), QStringLiteral("10"), QStringLiteral("10"), QStringLiteral("2× Ø6.6 THRU"),
          QStringLiteral("30"), QStringLiteral("35"), QStringLiteral("40"), QStringLiteral("60"), QStringLiteral("R5"),
          QStringLiteral("R5")}},
        {QStringLiteral("lofted-handle"),
         {QStringLiteral("10"), QStringLiteral("10"), QStringLiteral("100"), QStringLiteral("20"), QStringLiteral("40"),
          QStringLiteral("5"), QStringLiteral("Ø12")}},
        {QStringLiteral("mirrored-symmetrical-bracket"),
         {QStringLiteral("10"), QStringLiteral("10"), QStringLiteral("10"), QStringLiteral("20"), QStringLiteral("2× R4"),
          QStringLiteral("40"), QStringLiteral("60")}},
        {QStringLiteral("mounting-plate-with-linear-pattern-of-slots"),
         {QStringLiteral("10"), QStringLiteral("10"), QStringLiteral("100"), QStringLiteral("14× R3"), QStringLiteral("15"),
          QStringLiteral("30"), QStringLiteral("3× 20"), QStringLiteral("60"), QStringLiteral("8")}},
        {QStringLiteral("shelled-enclosure-with-draft-and-bosses"),
         {QStringLiteral("12"), QStringLiteral("12"), QStringLiteral("12"), QStringLiteral("12"), QStringLiteral("17"),
          QStringLiteral("35"), QStringLiteral("4× Ø8"), QStringLiteral("50"), QStringLiteral("80"),
          QStringLiteral("WALL THICKNESS 2\nDRAFT 3°")}},
    };
    const QByteArray shots = qgetenv("BL_DRAWING_SHOTS");
    for (const DraftingStandard standard : {DraftingStandard::Iso, DraftingStandard::Ansi}) {
        int parts = 0;
        for (const QFileInfo& f : QDir(QStringLiteral(BL_BENCH_PARTS)).entryInfoList({QStringLiteral("*.blpart")})) {
            SCOPED_TRACE((f.fileName() + (standard == DraftingStandard::Iso ? QStringLiteral(" ISO") : QStringLiteral(" ANSI"))).toStdString());
            assembly::PartCache cache;
            DrawingModel m = newDrawing(standard);
            Sheet& s = m.sheets.front();
            QString error;
            ASSERT_TRUE(autoDrawing(m, s, f.absoluteFilePath(), cache, {}, &error)) << error.toStdString();
            ++parts;
            const DimensionCheck check = checkDimensions(m, s);
            EXPECT_GT(check.needed, 4);
            EXPECT_TRUE(check.complete()) << check.missing.join(QStringLiteral("; ")).toStdString();
            for (const Annotation& n : s.annotations) {
                EXPECT_EQ(n.state, AnnotationState::Ok) << n.message.toStdString();
            }
            const QStringList bad = troubles(m, s);
            EXPECT_TRUE(bad.isEmpty()) << bad.join(QStringLiteral("; ")).toStdString();
            if (const auto it = expected.find(f.completeBaseName()); it != expected.end()) {
                QStringList wanted = it->second;
                wanted.sort();
                EXPECT_EQ(textsOf(m, s), wanted) << textsOf(m, s).join(QStringLiteral(" | ")).toStdString();
            }
            if (!shots.isEmpty()) {
                needFonts();
                imageOf(displayOf(m, s, f.completeBaseName()), 110.0)
                    .save(QString::fromLocal8Bit(shots) + QLatin1Char('/') +
                          (standard == DraftingStandard::Iso ? QStringLiteral("iso-") : QStringLiteral("ansi-")) +
                          f.completeBaseName() + QStringLiteral(".png"));
            }
        }
        EXPECT_EQ(parts, 10);
    }
}

// The same drawings as they were approved, to a twentieth of a millimetre. After a wanted change, look
// at the new ones and run with BL_UPDATE_GOLDEN=1.
TEST(Drawing, GoldenDrawings) {
    static const QRegularExpression number(QStringLiteral(R"(-?\d+\.?\d*)"));
    const bool update = qEnvironmentVariableIsSet("BL_UPDATE_GOLDEN");
    for (const QFileInfo& f : QDir(QStringLiteral(BL_BENCH_PARTS)).entryInfoList({QStringLiteral("*.blpart")})) {
        SCOPED_TRACE(f.fileName().toStdString());
        assembly::PartCache cache;
        DrawingModel m = newDrawing();
        ASSERT_TRUE(autoDrawing(m, m.sheets.front(), f.absoluteFilePath(), cache));
        const QString made = QString::fromUtf8(svgOf(displayOf(m, m.sheets.front(), f.completeBaseName())));
        QFile golden(QStringLiteral(BL_GOLDEN "/%1.svg").arg(f.completeBaseName()));
        if (update) {
            ASSERT_TRUE(golden.open(QIODevice::WriteOnly));
            golden.write(made.toUtf8());
            continue;
        }
        ASSERT_TRUE(golden.open(QIODevice::ReadOnly)) << "no approved drawing";
        const QString approved = QString::fromUtf8(golden.readAll()).remove(QLatin1Char('\r'));
        const QStringList a = approved.split(QLatin1Char('\n')), b = made.split(QLatin1Char('\n'));
        EXPECT_EQ(a.size(), b.size());
        int differences = 0;
        for (qsizetype i = 0; i < std::min(a.size(), b.size()) && differences < 3; ++i) {
            bool same = QString(a[i]).replace(number, QStringLiteral("#")) == QString(b[i]).replace(number, QStringLiteral("#"));
            QRegularExpressionMatchIterator p = number.globalMatch(a[i]), q = number.globalMatch(b[i]);
            while (same && p.hasNext() && q.hasNext()) {
                same = std::abs(p.next().captured().toDouble() - q.next().captured().toDouble()) <= 0.05;
            }
            if (!same) {
                ++differences;
                ADD_FAILURE() << "line " << i + 1 << ":\n  " << a[i].left(200).toStdString() << "\n  " << b[i].left(200).toStdString();
            }
        }
    }
}

TEST(Drawing, AssembliesGetABillOfMaterialsAndBalloons) {
    QTemporaryDir dir;
    const QString plateFile = dir.filePath(QStringLiteral("plate.blpart")), pinFile = dir.filePath(QStringLiteral("pin.blpart")),
                  file = dir.filePath(QStringLiteral("two pins.blasm"));
    save(plate(), plateFile);
    save(extrudedPart([](sketch::Sketch& s) { s.addCircle(0, 0, 5); }, 30.0), pinFile);
    assembly::AssemblyModel a;
    const auto place = [&a](const QString& part, const char* name, double x, double y) {
        assembly::Component c;
        c.name = QLatin1String(name);
        c.file = part;
        c.placement.position = gp_XYZ(x, y, 0.0);
        c.fixed = true;
        a.components.push_back(c);
    };
    place(plateFile, "plate-1", 0, 0);
    place(pinFile, "pin-1", 20, 15);
    place(pinFile, "pin-2", 80, 15);
    assembly::PartCache cache;
    assembly::rebuild(a, cache);
    QString error;
    ASSERT_TRUE(assembly::saveAssembly(a, file, &error)) << error.toStdString();

    DrawingModel m = newDrawing();
    Sheet& s = m.sheets.front();
    ASSERT_TRUE(autoDrawing(m, s, file, cache, {}, &error)) << error.toStdString();
    const auto table = std::find_if(s.annotations.begin(), s.annotations.end(),
                                    [](const Annotation& n) { return n.type == AnnotationType::Table; });
    ASSERT_NE(table, s.annotations.end());
    const std::vector<QStringList> rows = tableRows(m, s, *table);
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_TRUE(rows[1].contains(QStringLiteral("plate"))) << rows[1].join(QLatin1Char('|')).toStdString();
    EXPECT_TRUE(rows[2].contains(QStringLiteral("2"))) << rows[2].join(QLatin1Char('|')).toStdString();
    QStringList balloons;
    for (const Annotation& n : s.annotations) {
        if (n.type == AnnotationType::Balloon) {
            EXPECT_EQ(n.state, AnnotationState::Ok) << n.message.toStdString();
            balloons << textOf(m, s, n);
        }
    }
    balloons.sort();
    EXPECT_EQ(balloons, (QStringList{QStringLiteral("1"), QStringLiteral("2")}));
    const QStringList bad = troubles(m, s);
    EXPECT_TRUE(bad.isEmpty()) << bad.join(QStringLiteral("; ")).toStdString();
    EXPECT_TRUE(autoBalloons(m, s, s.views.back().id).empty());
    EXPECT_TRUE(usesFile(m, pinFile));
    EXPECT_FALSE(usesFile(m, dir.filePath(QStringLiteral("other.blpart"))));
    if (const QByteArray shots = qgetenv("BL_DRAWING_SHOTS"); !shots.isEmpty()) {
        needFonts();
        imageOf(displayOf(m, s, QStringLiteral("two pins")), 110.0).save(QString::fromLocal8Bit(shots) + QStringLiteral("/assembly.png"));
    }
}

TEST(Drawing, AutoDrawingOfTheBenchmarkAssemblies) {
    needFonts();
    using Make = bench::BenchAssembly (*)(const QString&);
    for (const auto& [name, make] : {std::pair<const char*, Make>{"hinge", bench::hingeAssembly},
                                     std::pair<const char*, Make>{"shaft", bench::shaftAssembly},
                                     std::pair<const char*, Make>{"vice", bench::viceAssembly}}) {
        SCOPED_TRACE(name);
        QTemporaryDir dir;
        assembly::AssemblyModel a = make(dir.path()).model;
        const QString file = dir.filePath(QLatin1String(name) + QStringLiteral(".blasm"));
        assembly::PartCache cache;
        assembly::rebuild(a, cache, dir.path());
        ASSERT_TRUE(assembly::saveAssembly(a, file));
        DrawingModel m = newDrawing();
        Sheet& s = m.sheets.front();
        ASSERT_TRUE(autoDrawing(m, s, file, cache));
        EXPECT_EQ(s.views.size(), 4u);
        size_t balloons = 0;
        for (const Annotation& n : s.annotations) {
            balloons += n.type == AnnotationType::Balloon;
            EXPECT_EQ(n.state, AnnotationState::Ok) << n.message.toStdString();
        }
        EXPECT_EQ(balloons, assembly::billOfMaterials(a, assembly::BomKind::TopLevel).size());
        const QStringList bad = troubles(m, s);
        EXPECT_TRUE(bad.isEmpty()) << bad.join(QStringLiteral("; ")).toStdString();
        if (const QByteArray shots = qgetenv("BL_DRAWING_SHOTS"); !shots.isEmpty()) {
            imageOf(displayOf(m, s, QLatin1String(name)), 110.0)
                .save(QString::fromLocal8Bit(shots) + QStringLiteral("/assembly-") + QLatin1String(name) + QStringLiteral(".png"));
        }
    }
}

// PLAN.md 12: "bench vice exploded, with explode lines in its drawing".
TEST(Drawing, ExplodedViceWithItsExplodeLines) {
    QTemporaryDir dir;
    assembly::AssemblyModel a = bench::explodedVice(dir.path()).model;
    const QString file = dir.filePath(QStringLiteral("vice.blasm"));
    assembly::PartCache cache;
    assembly::rebuild(a, cache, dir.path());
    ASSERT_TRUE(assembly::saveAssembly(a, file));
    DrawingModel m = newDrawing();
    Sheet& s = m.sheets.front();
    View front;
    front.file = file;
    front.at = {150, 150};
    front.scale = 0.5;
    const QUuid assembled = addView(m, s, front);
    front.id = QUuid::createUuid(); // a second view
    front.exploded = a.exploded;
    front.at = {150, 60};
    const QUuid exploded = addView(m, s, front);
    rebuild(m, cache, dir.path());
    View right;
    right.kind = ViewKind::Projected;
    right.parent = exploded;
    right.side = Side::Right;
    right.at = {320, 60};
    const QUuid side = addView(m, s, right);
    rebuild(m, cache, dir.path());

    const View& plain = *s.view(assembled);
    const View& apart = *s.view(exploded);
    EXPECT_EQ(apart.state, ViewState::Ok) << apart.message.toStdString();
    EXPECT_TRUE(plain.explodeLines.empty());
    ASSERT_EQ(apart.explodeLines.size(), 11u);
    EXPECT_EQ(s.view(side)->explodeLines.size(), 11u); // a projected view shows them too
    // Taken apart it is wider and taller: the screw 120 to the left, the sliding jaw past the base's
    // end on the right, the fixed jaw's plate 70 up.
    EXPECT_NEAR(apart.projection->box.x0, plain.projection->box.x0 - 120.0, 5e-3);
    EXPECT_GT(apart.projection->box.x1, plain.projection->box.x1);
    EXPECT_GT(apart.projection->box.height(), plain.projection->box.height() + 60.0);
    // Thin chain lines, one for each line seen from the front (none lies along the line of sight).
    const auto chains = [&](const View& v) {
        return std::ranges::count_if(itemsOf(m, s, v), [](const Item& i) { return i.layer == Layer::Centre; });
    };
    EXPECT_EQ(chains(apart) - chains(plain), 11);
    EXPECT_EQ(chains(*s.view(side)), 3); // from the side: the three going up; the others run along the line of sight

    // Its bill of materials, and a balloon on each item where the component is shown: all but the
    // handle, seen end on behind its knob.
    ASSERT_FALSE(addBom(m, s, exploded).isNull());
    const std::vector<QUuid> balloons = autoBalloons(m, s, exploded);
    EXPECT_EQ(balloons.size() + 1, assembly::billOfMaterials(a, assembly::BomKind::TopLevel).size());
    rebuild(m, cache, dir.path());
    for (const Annotation& n : s.annotations) {
        EXPECT_EQ(n.state, AnnotationState::Ok) << n.message.toStdString();
    }

    // Kept in the file; a view of an exploded view the assembly no longer has shows it assembled.
    const QString drawingFile = dir.filePath(QStringLiteral("vice.bldraw"));
    ASSERT_TRUE(saveDrawing(m, drawingFile));
    LoadedDrawing loaded = loadDrawing(drawingFile);
    ASSERT_TRUE(loaded.ok);
    rebuild(loaded.model, cache, dir.path());
    EXPECT_EQ(loaded.model.sheets.front().view(exploded)->exploded, a.exploded);
    EXPECT_EQ(loaded.model.sheets.front().view(exploded)->explodeLines.size(), 11u);
    loaded.model.sheets.front().view(exploded)->exploded = QUuid::createUuid();
    rebuild(loaded.model, cache, dir.path());
    EXPECT_EQ(loaded.model.sheets.front().view(exploded)->state, ViewState::Warning);
    EXPECT_TRUE(loaded.model.sheets.front().view(exploded)->explodeLines.empty());
    if (const QByteArray shots = qgetenv("BL_DRAWING_SHOTS"); !shots.isEmpty()) {
        needFonts();
        imageOf(displayOf(m, s, QStringLiteral("vice")), 110.0).save(QString::fromLocal8Bit(shots) + QStringLiteral("/exploded-vice.png"));
    }
}

// --- Output --------------------------------------------------------------------------------------------------------------------

TEST(Drawing, PdfPagesHaveTheirPapersSize) {
    needFonts();
    QTemporaryDir dir;
    assembly::PartCache cache;
    DrawingModel m = newDrawing();
    ASSERT_TRUE(autoDrawing(m, m.sheets.front(), benchPart("l-bracket-with-holes-and-fillets"), cache));
    Sheet second;
    second.name = QStringLiteral("Sheet2");
    second.paper = Paper::A3;
    m.sheets.push_back(second);
    const QString file = dir.filePath(QStringLiteral("bracket.pdf"));
    QString error;
    ASSERT_TRUE(writePdf({displayOf(m, m.sheets[0]), displayOf(m, m.sheets[1])}, file, QStringLiteral("Bracket"), &error)) << error.toStdString();
    QFile f(file);
    ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    const QString text = QString::fromLatin1(f.readAll());
    EXPECT_TRUE(text.startsWith(QLatin1String("%PDF-")));
    static const QRegularExpression box(QStringLiteral(R"(/MediaBox \[0 0 ([\d.]+) ([\d.]+)\])"));
    QList<std::pair<double, double>> pages;
    for (QRegularExpressionMatchIterator it = box.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch p = it.next();
        pages.append({p.captured(1).toDouble() * 25.4 / 72.0, p.captured(2).toDouble() * 25.4 / 72.0});
    }
    ASSERT_EQ(pages.size(), 2);
    EXPECT_NEAR(pages[0].first, 297.0, 0.5);
    EXPECT_NEAR(pages[0].second, 210.0, 0.5);
    EXPECT_NEAR(pages[1].first, 420.0, 0.5);
    EXPECT_NEAR(pages[1].second, 297.0, 0.5);
    EXPECT_FALSE(writePdf({displayOf(m, m.sheets[0])}, dir.filePath(QStringLiteral("no/such/folder.pdf")), {}, &error));
    EXPECT_FALSE(error.isEmpty());
}

TEST(Drawing, PicturesAreAtScale) {
    needFonts();
    drawing::Display d; // X11 has a Display too
    d.width = 100.0;
    d.height = 50.0;
    Item line;
    line.layer = Layer::Visible;
    line.shape = Curve2::line({20, 10}, {80, 10}); // 60 mm long, 10 mm above the bottom
    d.items.push_back(line);
    const QImage image = imageOf(d, 254.0); // ten dots to the millimetre
    ASSERT_EQ(image.width(), 1000);
    ASSERT_EQ(image.height(), 500);
    Box2 dark;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (qGray(image.pixel(x, y)) < 128) {
                dark.add(P2{x / 10.0, 50.0 - y / 10.0});
            }
        }
    }
    EXPECT_NEAR(dark.x0, 20.0, 0.4);
    EXPECT_NEAR(dark.x1, 80.0, 0.4);
    EXPECT_NEAR(dark.middle().y, 10.0, 0.2);
}

TEST(Drawing, PrintsAtTrueSizeOnAnyPaper) {
    needFonts();
    drawing::Display d; // X11 has a Display too
    d.width = 100.0;
    d.height = 50.0;
    Item line;
    line.layer = Layer::Visible;
    line.shape = Curve2::line({10, 25}, {90, 25}); // 80 mm, half way up
    d.items.push_back(line);
    const auto printed = [&d](QSizeF paper, bool shrink) {
        QImage page((paper * 10.0).toSize(), QImage::Format_RGB32); // ten dots to the millimetre
        page.fill(Qt::white);
        QPainter painter(&page);
        paintPage(painter, d, 254.0, paper, shrink);
        painter.end();
        Box2 dark;
        for (int y = 0; y < page.height(); ++y) {
            for (int x = 0; x < page.width(); ++x) {
                if (qGray(page.pixel(x, y)) < 128) {
                    dark.add(P2{x / 10.0, y / 10.0});
                }
            }
        }
        return dark;
    };
    const Box2 larger = printed({210, 148}, true); // in the middle of larger paper, not blown up
    EXPECT_NEAR(larger.width(), 80.0, 0.4);
    EXPECT_NEAR(larger.middle().x, 105.0, 0.2);
    EXPECT_NEAR(larger.middle().y, 74.0, 0.2);
    EXPECT_NEAR(printed({95, 50}, false).width(), 80.0, 0.4);
    EXPECT_NEAR(printed({50, 50}, true).width(), 40.0, 0.4);
}

TEST(Drawing, ExportsEverySheet) {
    needFonts();
    QTemporaryDir dir;
    DrawingModel m = newDrawing();
    Sheet second;
    second.name = QStringLiteral("Parts/Detail");
    m.sheets.push_back(second);
    second.name = QStringLiteral("Parts:Detail"); // the same once it is a file name
    m.sheets.push_back(second);
    QString error;
    const auto names = [&](const char* file) {
        QStringList out;
        for (const QString& f : exportSheets(m, QStringLiteral("Vice"), dir.filePath(QLatin1String(file)), &error)) {
            EXPECT_GT(QFileInfo(f).size(), 500) << f.toStdString();
            out << QFileInfo(f).fileName();
        }
        return out.join(QLatin1Char('|')).toStdString();
    };
    EXPECT_EQ(names("vice.pdf"), "vice.pdf");
    EXPECT_EQ(names("vice.dxf"), "vice-Sheet1.dxf|vice-Parts_Detail.dxf|vice-Parts_Detail (2).dxf");
    EXPECT_EQ(names("vice.SVG"), "vice-Sheet1.svg|vice-Parts_Detail.svg|vice-Parts_Detail (2).svg");
    m.sheets.resize(1);
    EXPECT_EQ(names("one.dxf"), "one.dxf");
    EXPECT_TRUE(error.isEmpty()) << error.toStdString();
    EXPECT_EQ(names("vice.doc"), "");
    EXPECT_FALSE(error.isEmpty());
    error.clear();
    EXPECT_EQ(names("no/such/folder/vice.svg"), "");
    EXPECT_FALSE(error.isEmpty());
}

TEST(Drawing, CrashedSessionsGiveDrawingsBack) {
    assembly::PartCache cache;
    DrawingModel m = newDrawing();
    ASSERT_TRUE(autoDrawing(m, m.sheets.front(), benchPart("l-bracket-with-holes-and-fillets"), cache));
    QTemporaryDir root;
    doc::AutosaveSession crashed(root.path());
    const auto save = [&m](const QString& path, QString* error) { return saveDrawing(m, path, error); };
    ASSERT_TRUE(crashed.write(QUuid::createUuid(), QLatin1String(kDrawingExtension), save, QStringLiteral("Drawing1"), {}, 1));
    crashed.leaveForRecovery();

    doc::AutosaveSession next(root.path());
    const std::vector<doc::RecoverableDocument> found = next.findRecoverable();
    ASSERT_EQ(found.size(), 1u);
    EXPECT_TRUE(found[0].file.endsWith(QStringLiteral(".bldraw")));
    LoadedDrawing loaded = loadDrawing(found[0].file);
    ASSERT_TRUE(loaded.ok);
    rebuild(loaded.model, cache, QFileInfo(found[0].file).absolutePath()); // the part is found from the autosave folder too
    EXPECT_TRUE(sameInput(loaded.model, m));
    for (const View& v : loaded.model.sheets.front().views) {
        EXPECT_EQ(v.state, ViewState::Ok) << v.message.toStdString();
    }
    next.discard(found[0]);
}

TEST(Drawing, DxfHasEveryLineOnItsLayer) {
    assembly::PartCache cache;
    DrawingModel m = newDrawing();
    ASSERT_TRUE(autoDrawing(m, m.sheets.front(), benchPart("counterbore-and-countersink-holes"), cache));
    const QList<QByteArray> lines = dxfOf(displayOf(m, m.sheets.front())).replace('\r', "").split('\n');
    ASSERT_GT(lines.size(), 100);
    EXPECT_EQ(lines[lines.back().isEmpty() ? lines.size() - 2 : lines.size() - 1].trimmed(), "EOF");
    // Pairs of group code and value all the way; every handle once.
    std::map<QByteArray, int> kinds, layers;
    std::set<QByteArray> handles;
    QByteArray entity;
    bool entities = false;
    double left = 1e9, right = -1e9;
    for (qsizetype i = 0; i + 1 < lines.size(); i += 2) {
        bool isNumber = false;
        const int code = lines[i].trimmed().toInt(&isNumber);
        ASSERT_TRUE(isNumber) << "line " << i + 1 << ": " << lines[i].constData();
        const QByteArray value = lines[i + 1].trimmed();
        if (code == 2 && value == "ENTITIES") {
            entities = true;
        } else if (code == 0) {
            entity = value;
            entities = entities && value != "ENDSEC";
            if (entities) {
                ++kinds[value];
            }
        } else if (code == 5 && entity != "DIMSTYLE") {
            EXPECT_TRUE(handles.insert(value).second) << "twice: " << value.constData();
        } else if (code == 8 && entities) {
            ++layers[value];
        } else if (code == 10 && entities && entity == "LINE") {
            left = std::min(left, value.toDouble());
            right = std::max(right, value.toDouble());
        }
    }
    EXPECT_GT(kinds["LINE"], 50);
    EXPECT_GE(kinds["CIRCLE"], 8);
    EXPECT_GT(kinds["TEXT"], 10);
    EXPECT_GT(layers[styleOf(Layer::Hidden).name], 4);
    EXPECT_GT(layers[styleOf(Layer::Centre).name], 4);
    EXPECT_GT(layers[styleOf(Layer::Dimension).name], 10);
    EXPECT_GE(left, 0.0);
    EXPECT_LE(right, 297.0);
}
