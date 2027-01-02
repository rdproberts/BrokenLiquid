// blcli: BrokenLiquid from the command line (PLAN.md 6.11), without a window.

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyExchange.h"
#include "assembly/Mass.h"
#include "assembly/Urdf.h"
#include "bl/Version.h"
#include "board/BoardDocument.h"
#include "board/CopperFill.h"
#include "board/FileCheck.h"
#include "board/FinishedBoard.h"
#include "board/FitCheck.h"
#include "board/GerberView.h"
#include "board/LibraryReview.h"
#include "board/PageOutput.h"
#include "board/read/WiringFiles.h"
#include "electrical/WiringDocument.h"
#include "doc/Document.h"
#include "doc/Equations.h"
#include "doc/Materials.h"
#include "doc/PartExchange.h"
#include "drawing/Package.h"
#include "drawing/AutoDrawing.h"
#include "drawing/DrawingDocument.h"
#include "drawing/Output.h"
#include "electrical/Reports.h"
#include "electrical/WiringCheck.h"
#include "electrical/WiringDocument.h"
#include "kernel/Export.h"
#include "kernel/ShapeInfo.h"
#include "kernel/StepAssembly.h"
#include "mcp/Headless.h"
#include "mcp/Window.h"
#include "python/Headless.h"
#include "python/Host.h"

#include <QCommandLineParser>
#include <QDate>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>

#include <algorithm>
#include <cmath>
#include <set>

namespace {

using bl::python::print;

const char* const kHelp = R"(BrokenLiquid from the command line

  blcli convert <in> <out>      Parts, assemblies, STEP, IGES, BREP, STL, OBJ and 3MF files to
                                .step, .iges, .brep, .stl, .obj, .glb, .3mf or .blpart; drawings
                                to .pdf, .dxf, .svg or .png; assemblies also to .urdf for robot
                                simulators (meshes in a folder beside it)
                                wiring projects, netlists and text harnesses to .blelec,
                                .harness, .yaml, .net, .signals or .blocks (all parts and nets)
                                circuits (.blpcb) to .pdf with links and bookmarks, .dxf, .svg or .png,
                                and their boards to the 3D formats
      --quality <q>             of meshes: coarse, normal (default), fine
      --tolerance <mm>          of meshes: how far they may be from the shape
      --plate-only              of boards in 3D, also those in assemblies: without components
      --min-height <mm>         without components shorter than this
      --copper                  with solid copper by layer and net
      --unplated                with plated holes bare, in STEP
      --pages <list>            of circuits: "1-3,5". All without it
      --colour                  of circuits: symbols, wires and names in colour, not in black
  blcli drawing <model> <out>   Makes a drawing of a part or assembly: .pdf, .dxf, .svg, .png or .bldraw
      --standard <s>            ISO (default) or ANSI
      --sheet <paper>           A4 to A0, "ANSI A" to "ANSI E"; without it, the one that fits
  blcli report <project.blelec> <name> --csv <out.csv>
                                Write a preset or saved wiring report.
  blcli gerber <files> [--picture out.png]
                                List Gerber and drill layers. Save a true-size PNG or SVG.
  blcli check-board <design.blpcb> [--clearance mm] [--housing file]
                                Whether placed parts run into each other or into a housing, which
                                stands in board coordinates. Exit code 3: something was found
  blcli check-circuit <design.blpcb> [--errors]
                                What is joined or open in a circuit that should not be.
                                --errors: without warnings. Exit code 3: something was found
  blcli check-wiring <project.blelec> [--errors]
                                What the wires join or leave open and should not, and what does not
                                fit. --errors: without warnings. Exit code 3: something was found
  blcli check-files <design.blpcb> <files>
                                Whether files for a factory show this board: a folder, a ZIP file or
                                one file, of Gerber, drill, placement and parts lists. Exit code 3:
                                something is different
  blcli check-library <folder|design.blpcb> [component]
                                Check components with their symbols, footprints and bodies.
                                Exit code 3: something was found
  blcli massprops <file>        Volume, area, mass and centre of mass
      --material <name>         for a part that has none
  blcli info <file>             What is in a file, and whether everything in it builds
      --self-contained          it is a problem too when it uses a file outside its folder
  blcli run <script.py> [...]   Runs a Python script; the rest of the line is its arguments
      --param <name=value>      before the script, as often as needed: bl.params[name] in it
  --param <name=value>          convert, massprops and info: sets a value of the part first, as
                                its equations would ("Width=40", "Extrude1.Depth=1 in")
                                convert, massprops and info end with 3, and say what it is, when
                                something in the file does not build
  --text                        convert to .blpart or .blpcb: plain text, for version control
  blcli mcp                     An MCP server on standard input and output, for AI assistants:
                                they model, measure and look at parts through it

  blcli --version
)";

// --param name=value of convert, massprops and info, in the order given.
QStringList g_params;

// Sets the part's values from g_params. False, with why, when they do not fit or leave a feature that was
// fine without them unbuilt (unless `anyway`: whoever asks lists what is wrong).
bool applyParams(bl::doc::DocumentBase* d, QString* error, bool anyway = false) {
    if (g_params.isEmpty()) {
        return true;
    }
    auto* part = qobject_cast<bl::doc::Document*>(d);
    if (!part) {
        *error = QStringLiteral("--param sets values of parts only.");
        return false;
    }
    std::set<QUuid> broken;
    for (const bl::doc::Feature& f : part->model().features) {
        if (f.state == bl::doc::FeatureState::Error) {
            broken.insert(f.id);
        }
    }
    for (const QString& param : g_params) {
        const qsizetype equals = param.indexOf(QLatin1Char('='));
        if (equals <= 0) {
            *error = QStringLiteral("--param takes name=value, not %1.").arg(param);
            return false;
        }
        const QString name = param.left(equals).trimmed(), value = param.mid(equals + 1).trimmed();
        bool set = false;
        part->transact(QStringLiteral("Set %1").arg(name), [&](bl::doc::PartModel& m) {
            set = bl::doc::setModelValue(m, name, value, error);
            return set;
        });
        if (!set) {
            return false;
        }
    }
    QStringList now;
    for (const bl::doc::Feature& f : part->model().features) {
        if (f.state == bl::doc::FeatureState::Error && !f.suppressed && !broken.contains(f.id)) {
            now << QStringLiteral("%1: %2").arg(f.name, f.message);
        }
    }
    if (!anyway && !now.isEmpty()) {
        *error = QStringLiteral("With %1 the part does not build. %2").arg(g_params.join(QStringLiteral(", ")), now.join(QLatin1Char(' ')));
        return false;
    }
    return true;
}

// Says what went wrong and gives the exit code for it.
int failed(const QString& why) {
    print(QStringLiteral("blcli: %1\n").arg(why), true);
    return 1;
}

// What in a part or an assembly did not build or does not work out.
QStringList problemsIn(const bl::doc::DocumentBase* d) {
    QStringList problems;
    if (const auto* part = qobject_cast<const bl::doc::Document*>(d)) {
        problems = bl::doc::partProblems(part->model());
    } else if (const auto* a = qobject_cast<const bl::assembly::AssemblyDocument*>(d)) {
        for (const bl::assembly::Component& c : a->model().components) {
            if (!c.suppressed && (c.state != bl::assembly::ComponentState::Ok || !c.message.isEmpty())) {
                problems << c.name + QStringLiteral(": ") + c.message;
            }
        }
        for (const bl::assembly::Mate& mate : a->model().mates) {
            if (mate.state == bl::assembly::MateState::Conflicting || mate.state == bl::assembly::MateState::Broken ||
                mate.state == bl::assembly::MateState::Unsupported) {
                problems << mate.name + QStringLiteral(": ") + mate.message;
            }
        }
    }
    return problems;
}

// The end of a command that did its work: 3, with what is wrong in the file, if it is not as it was meant.
int doneWith(const bl::doc::DocumentBase* d) {
    const QStringList problems = problemsIn(d);
    for (const QString& p : problems) {
        print(QStringLiteral("problem: ") + p + QLatin1Char('\n'), true);
    }
    return problems.isEmpty() ? 0 : 3;
}

int wrongUse(const QString& why) {
    print(QStringLiteral("blcli: %1\nblcli --help lists what it can do.\n").arg(why), true);
    return 2;
}

void line(const QString& name, const QString& value) { print(QStringLiteral("%1 %2\n").arg(name + QLatin1Char(':'), -14).arg(value)); }

QString number(double v) { return QString::number(v, 'g', 10); }

QString point(const gp_Pnt& p) { return QStringLiteral("%1, %2, %3").arg(number(p.X()), number(p.Y()), number(p.Z())); }

std::optional<bl::kernel::MeshQuality> qualityNamed(const QString& name) {
    if (name.isEmpty() || name == QLatin1String("normal")) {
        return bl::kernel::MeshQuality::Normal;
    }
    if (name == QLatin1String("coarse")) {
        return bl::kernel::MeshQuality::Coarse;
    }
    if (name == QLatin1String("fine")) {
        return bl::kernel::MeshQuality::Fine;
    }
    return std::nullopt;
}

int writeSheets(const bl::drawing::DrawingModel& model, const QString& title, const QString& out) {
    QString error;
    const QStringList files = bl::drawing::exportSheets(model, title, out, &error);
    for (const QString& f : files) {
        print(QDir::toNativeSeparators(f) + QLatin1Char('\n'));
    }
    return error.isEmpty() ? 0 : failed(error);
}

// What --quality and --tolerance say; nullopt after saying what is wrong with them.
std::optional<bl::kernel::ExportOptions> meshOptions(const QCommandLineParser& cli) {
    bl::kernel::ExportOptions options;
    const std::optional<bl::kernel::MeshQuality> q = qualityNamed(cli.value(QStringLiteral("quality")));
    if (!q) {
        wrongUse(QStringLiteral("the quality is coarse, normal or fine."));
        return std::nullopt;
    }
    options.quality = *q;
    if (cli.isSet(QStringLiteral("tolerance"))) {
        if (cli.isSet(QStringLiteral("quality"))) {
            wrongUse(QStringLiteral("give --quality or --tolerance, not both: each says how fine the mesh is."));
            return std::nullopt;
        }
        bool ok = false;
        options.tolerance = cli.value(QStringLiteral("tolerance")).toDouble(&ok);
        if (!ok || !(options.tolerance > 0.0)) {
            wrongUse(QStringLiteral("the tolerance is a number of millimetres above 0."));
            return std::nullopt;
        }
    }
    return options;
}

// Options that would do nothing for what is written are refused, so that nobody counts on them.
bool optionsFit(const QCommandLineParser& cli, const QString& out) {
    const QString suffix = QFileInfo(out).suffix().toLower();
    const auto format = bl::kernel::exportFormatFor(out.toStdWString());
    const bool mesh = suffix == QLatin1String("urdf") || (format && bl::kernel::isMeshFormat(*format));
    if (!mesh && (cli.isSet(QStringLiteral("quality")) || cli.isSet(QStringLiteral("tolerance")))) {
        wrongUse(QStringLiteral("--quality and --tolerance are for meshes: .stl, .obj, .glb, .3mf and .urdf."));
        return false;
    }
    const auto* kind = bl::python::documentTypes().forFile(out);
    if (cli.isSet(QStringLiteral("text")) && !(kind && kind->text)) {
        wrongUse(QStringLiteral("--text is for .blpart and .blpcb files."));
        return false;
    }
    return true;
}

// --pages and --colour of convert, for the pages of a circuit.
struct {
    QString pages;
    bool colour = false;
} g_circuit;

bool isSheet(const QString& file) {
    return QStringList{QStringLiteral("pdf"), QStringLiteral("dxf"), QStringLiteral("svg"), QStringLiteral("png")}.contains(QFileInfo(file).suffix().toLower());
}

int writePages(const bl::board::BoardDocument& d, const QString& out) {
    QString error;
    const QList<int> pages = bl::board::pagesFrom(g_circuit.pages, static_cast<int>(d.circuit().pages.size()), &error);
    if (!error.isEmpty()) {
        return wrongUse(error);
    }
    for (const QString& f : bl::board::exportPages(d.design(), d.title(), out, {pages, g_circuit.colour}, &error)) {
        print(QDir::toNativeSeparators(f) + QLatin1Char('\n'));
    }
    return error.isEmpty() ? 0 : failed(error);
}

int convert(const QString& in, const QString& out, const bl::kernel::ExportOptions& options, bool text,
            const bl::board::FinishOptions& finish) {
    bl::python::HeadlessHost host;
    QString error;
    const auto wireFormat = bl::board::read::wiringFormat(out);
    const bool wiring = QStringList{"blelec", "harness", "yaml", "export", "signals", "blocks"}.contains(wireFormat);
    bl::doc::DocumentBase* d = nullptr;
    if (wiring && !in.endsWith(".blelec", Qt::CaseInsensitive)) {
        try {
            auto changes = bl::electrical::exchange::preview({}, bl::board::read::openWiring(in));
            for (const auto& note : changes.notes) print(note + QLatin1Char('\n'), true);
            d = host.create(bl::electrical::kElectricalType, std::nullopt, &error);
            if (d) static_cast<bl::electrical::WiringDocument*>(d)->transact(QStringLiteral("Import Wiring"),
                [&](auto& p) { p = std::move(changes.table.project); return true; });
        } catch (const std::exception& e) { return failed(QString::fromUtf8(e.what())); }
    } else {
        d = host.open(in, &error);
    }
    if (!d || !applyParams(d, &error)) {
        return failed(error);
    }
    if (auto* project = qobject_cast<bl::electrical::WiringDocument*>(d); project && wireFormat != "blelec") {
        try { bl::board::read::writeWiring(project->project(), out, wireFormat); }
        catch (const std::exception& e) { return failed(QString::fromUtf8(e.what())); }
        print(QDir::toNativeSeparators(out) + QLatin1Char('\n'));
        return 0;
    }
    if (const auto* drawing = qobject_cast<bl::drawing::DrawingDocument*>(d)) {
        return writeSheets(drawing->model(), drawing->title(), out);
    }
    if (const auto* board = qobject_cast<bl::board::BoardDocument*>(d); board && isSheet(out)) {
        return writePages(*board, out);
    }
    auto* part = qobject_cast<bl::doc::Document*>(d);
    const auto* target = bl::python::documentTypes().forFile(out);
    if (target && target->type == d->type() && !qobject_cast<bl::assembly::AssemblyDocument*>(d)) {
        d->setPlainText(text && target->text);
        if (!host.save(*d, out, &error)) {
            return failed(error);
        }
        print(QDir::toNativeSeparators(out) + QLatin1Char('\n'));
        return doneWith(d);
    }
    if (const auto* a = qobject_cast<bl::assembly::AssemblyDocument*>(d);
        a && QFileInfo(out).suffix().compare(QLatin1String("urdf"), Qt::CaseInsensitive) == 0) {
        const bl::assembly::UrdfResult urdf = bl::assembly::exportUrdf(a->model(), a->title(), out, options);
        if (!urdf.ok) {
            return failed(urdf.error);
        }
        for (const QString& note : urdf.notes) {
            print(QStringLiteral("note: ") + note + QLatin1Char('\n'), true);
        }
        print(QDir::toNativeSeparators(out) + QLatin1Char('\n'));
        return doneWith(d);
    }
    const std::optional<bl::kernel::ExportFormat> format = bl::kernel::exportFormatFor(out.toStdWString());
    if (!format) {
        return wrongUse(QStringLiteral("%1 cannot be written from %2.").arg(QFileInfo(out).fileName(), QFileInfo(in).fileName()));
    }
    const bool mesh = bl::kernel::isMeshFormat(*format);
    bl::kernel::ExportResult result;
    if (const auto* board = qobject_cast<bl::board::BoardDocument*>(d)) {
        result = bl::board::exportBoard(board->design(), out.toStdWString(), *format, finish, options);
    } else if (part) {
        const std::vector<bl::kernel::ExportBody> bodies = bl::doc::exportBodiesOf(part->model(), mesh);
        if (bodies.empty()) {
            return failed(QStringLiteral("%1 has no visible bodies.").arg(QFileInfo(in).fileName()));
        }
        result = bl::kernel::exportBodies(bodies, out.toStdWString(), *format, options);
    } else {
        const auto* a = qobject_cast<bl::assembly::AssemblyDocument*>(d);
        if (!a) {
            return failed(QStringLiteral("This document has no 3D model to export."));
        }
        const auto whole = bl::board::finishedAssembly(a->model(), mesh, false, finish);
        if (whole.instances.empty()) {
            return failed(QStringLiteral("%1 has no visible components.").arg(QFileInfo(in).fileName()));
        }
        result = bl::kernel::exportAssembly(a->title().toStdString(), whole.parts, whole.instances, out.toStdWString(), *format, options,
                                             whole.groups);
    }
    if (!result.ok) {
        return failed(QString::fromStdString(result.error));
    }
    if (!result.warning.empty()) {
        print(QStringLiteral("blcli: %1\n").arg(QString::fromStdString(result.warning)), true);
    }
    print(QDir::toNativeSeparators(out) + QLatin1Char('\n'));
    return doneWith(d);
}

int makeDrawing(const QString& in, const QString& out, const QString& standard, const QString& sheet) {
    bl::drawing::DrawingModel model;
    if (standard.compare(QLatin1String("ansi"), Qt::CaseInsensitive) == 0) {
        model.standard = bl::drawing::DraftingStandard::Ansi;
        model.firstAngle = false;
    } else if (!standard.isEmpty() && standard.compare(QLatin1String("iso"), Qt::CaseInsensitive) != 0) {
        return wrongUse(QStringLiteral("the standard is ISO or ANSI."));
    }
    bl::drawing::AutoDrawingOptions options;
    if (!sheet.isEmpty()) {
        for (const bl::drawing::PaperSize& p : bl::drawing::paperSizes()) {
            if (sheet.compare(QLatin1String(p.name), Qt::CaseInsensitive) == 0) {
                options.paper = p.paper;
            }
        }
        if (!options.paper) {
            return wrongUse(QStringLiteral("there is no paper %1.").arg(sheet));
        }
    }
    const QString extension = QFileInfo(out).suffix().toLower();
    if (!QStringList{QStringLiteral("pdf"), QStringLiteral("dxf"), QStringLiteral("svg"), QStringLiteral("png"), QStringLiteral("bldraw")}
             .contains(extension)) {
        return wrongUse(QStringLiteral("a drawing is written as .pdf, .dxf, .svg, .png or .bldraw."));
    }
    bl::python::HeadlessHost host;
    QString error;
    const std::shared_ptr<const bl::doc::PartModel> part = host.cache().get(in).part;
    if (!part) {
        return failed(host.cache().get(in).error);
    }
    model.units = part->units;
    model.sheets.front().name = QStringLiteral("Sheet1");
    model.properties.push_back({QStringLiteral("Date"), QDate::currentDate().toString(Qt::ISODate)});
    bl::drawing::DrawingDocument d(QFileInfo(in).completeBaseName(), std::move(model), host.cache());
    const bool done = d.transact(QStringLiteral("Auto Drawing"), [&](bl::drawing::DrawingModel& m) {
        return bl::drawing::autoDrawing(m, m.sheets.front(), in, host.cache(), options, &error);
    });
    if (!done) {
        return failed(error.isEmpty() ? QStringLiteral("the drawing could not be made.") : error);
    }
    if (extension == QLatin1String("bldraw")) {
        if (!host.save(d, out, &error)) {
            return failed(error);
        }
        print(QDir::toNativeSeparators(out) + QLatin1Char('\n'));
        return 0;
    }
    return writeSheets(d.model(), d.title(), out);
}

int massProperties(const QString& in, const QString& materialName) {
    bl::python::HeadlessHost host;
    QString error;
    bl::doc::DocumentBase* d = host.open(in, &error);
    if (!d || !applyParams(d, &error)) {
        return failed(error);
    }
    if (const auto* a = qobject_cast<bl::assembly::AssemblyDocument*>(d)) {
        const bl::assembly::MassSummary s = bl::assembly::massOf(a->model());
        line(QStringLiteral("Components"), QString::number(s.components));
        line(QStringLiteral("Volume"), number(s.volume) + QStringLiteral(" mm³"));
        line(QStringLiteral("Area"), number(s.area) + QStringLiteral(" mm²"));
        line(QStringLiteral("Mass"), number(s.mass) + QStringLiteral(" g"));
        line(QStringLiteral("Centre"), point(s.weighed() ? s.centreOfMass : s.centreOfVolume) + QStringLiteral(" mm"));
        if (!s.weightless.isEmpty()) {
            line(QStringLiteral("No material"), s.weightless.join(QStringLiteral(", ")));
        }
        return doneWith(d);
    }
    const auto* part = qobject_cast<bl::doc::Document*>(d);
    if (!part) {
        return failed(qobject_cast<bl::drawing::DrawingDocument*>(d)
                          ? QStringLiteral("a drawing has no mass.")
                          : QStringLiteral("This document has no mass."));
    }
    bl::doc::Material material = part->model().material;
    if (!materialName.isEmpty()) {
        const std::optional<bl::doc::Material> found = bl::doc::materialNamed(materialName, &error);
        if (!found) {
            return failed(error);
        }
        material = *found;
    }
    double volume = 0.0, area = 0.0, mass = 0.0;
    gp_XYZ moment;
    int bodies = 0;
    for (const bl::doc::Body& b : part->model().bodies) {
        if (!b.visible) { // as in assemblies and parts lists
            continue;
        }
        ++bodies;
        const bl::kernel::MassProperties p = bl::kernel::massProperties(b.shape, material.isSet() ? material.density : 1.0);
        volume += p.volume;
        area += p.area;
        mass += p.mass;
        moment += p.centre.XYZ() * p.mass;
    }
    line(QStringLiteral("Bodies"), QString::number(bodies));
    line(QStringLiteral("Volume"), number(volume) + QStringLiteral(" mm³"));
    line(QStringLiteral("Area"), number(area) + QStringLiteral(" mm²"));
    if (material.isSet()) {
        line(QStringLiteral("Material"), QStringLiteral("%1, %2 g/cm³").arg(material.name, number(material.density)));
        line(QStringLiteral("Mass"), number(mass) + QStringLiteral(" g"));
    }
    if (mass > 0.0) {
        line(QStringLiteral("Centre"), point(gp_Pnt(moment / mass)) + QStringLiteral(" mm"));
    }
    return doneWith(d);
}

int info(const QString& in, bool selfContained) {
    bl::python::HeadlessHost host;
    QString error;
    bl::doc::DocumentBase* d = host.open(in, &error);
    if (!d || !applyParams(d, &error, true)) {
        return failed(error);
    }
    QStringList problems = problemsIn(d), warnings; // of problems the program ends with 3
    line(QStringLiteral("Units"), QString::fromLatin1(bl::units::systemName(d->units().system)));
    line(QStringLiteral("Type"), d->type().key);
    if (const auto* part = qobject_cast<bl::doc::Document*>(d)) {
        const bl::doc::PartModel& m = part->model();
        line(QStringLiteral("Bodies"), QString::number(m.bodies.size()));
        line(QStringLiteral("Features"), QString::number(m.features.size()));
        if (m.material.isSet()) {
            line(QStringLiteral("Material"), m.material.name);
        }
        for (const bl::doc::Feature& f : m.features) {
            if (f.state == bl::doc::FeatureState::Warning) {
                warnings << m.featureName(f) + QStringLiteral(": ") + f.message;
            }
        }
    } else if (const auto* a = qobject_cast<bl::assembly::AssemblyDocument*>(d)) {
        line(QStringLiteral("Components"), QString::number(a->model().components.size()));
        line(QStringLiteral("Mates"), QString::number(a->model().mates.size()));
    } else if (const auto* drawing = qobject_cast<bl::drawing::DrawingDocument*>(d)) {
        line(QStringLiteral("Sheets"), QString::number(drawing->model().sheets.size()));
        for (const bl::drawing::Sheet& s : drawing->model().sheets) {
            line(s.name, QStringLiteral("%1, %2, %3 view(s)")
                             .arg(QLatin1String(bl::drawing::sizeOf(s.paper).name), bl::drawing::scaleText(s.scale))
                             .arg(s.views.size()));
            for (const bl::drawing::View& v : s.views) {
                if (v.state != bl::drawing::ViewState::Ok) {
                    problems << v.name + QStringLiteral(": ") + v.message;
                }
            }
            const auto dangling = std::count_if(s.annotations.begin(), s.annotations.end(), [](const bl::drawing::Annotation& x) {
                return x.state == bl::drawing::AnnotationState::Dangling;
            });
            if (dangling > 0) {
                problems << QStringLiteral("%1: %2 annotation(s) lost what they were attached to").arg(s.name).arg(dangling);
            }
        }
    }
    for (const bl::drawing::UsedFile& used : bl::drawing::usedFiles(*d)) {
        if (used.missing || !(used.outside || !used.instead.isEmpty())) {
            continue; // the component says so
        }
        const QString path = QDir::toNativeSeparators(used.path);
        if (selfContained) {
            problems << QStringLiteral("%1, used by %2, is outside its folder").arg(path, used.usedBy.join(QStringLiteral(", ")));
        } else {
            line(QStringLiteral("Outside"), path);
        }
    }
    for (const QString& p : std::as_const(problems)) {
        line(QStringLiteral("Problem"), p);
    }
    for (const QString& w : std::as_const(warnings)) {
        line(QStringLiteral("Warning"), w);
    }
    return problems.isEmpty() ? 0 : 3;
}

} // namespace

int main(int argc, char* argv[]) {
    bl::python::allowNoDisplay();
    QGuiApplication app(argc, argv); // not only Core: drawings are painted
    QCoreApplication::setApplicationName(QString::fromLatin1(bl::kAppName));
    QCoreApplication::setOrganizationName(QString::fromLatin1(bl::kOrgName));
    QCoreApplication::setApplicationVersion(QString::fromLatin1(bl::kVersion));
    bl::python::prepareHeadless();

    QStringList arguments = QCoreApplication::arguments().mid(1);
    if (arguments.isEmpty() || arguments.front() == QLatin1String("--help") || arguments.front() == QLatin1String("-h") ||
        arguments.front() == QLatin1String("/?") || arguments.front() == QLatin1String("help")) {
        print(QString::fromUtf8(kHelp));
        return arguments.isEmpty() ? 2 : 0;
    }
    if (arguments.front() == QLatin1String("--version") || arguments.front() == QLatin1String("-v")) {
        print(QStringLiteral("BrokenLiquid %1\n").arg(QLatin1String(bl::kVersion)));
        return 0;
    }
    const QString verb = arguments.takeFirst();
    if (verb == QLatin1String("check-library")) {
        if (arguments.isEmpty() || arguments.size() > 2) {
            return wrongUse(QStringLiteral("give a library folder or a board, and a component's name if you like"));
        }
        try {
            const QFileInfo file(arguments.first());
            const QString path = file.absoluteFilePath(), name = arguments.value(1);
            bl::board::LibraryIssues issues;
            if (file.isDir()) {
                if (!QFileInfo::exists(path + QStringLiteral("/library.json")) && !QDir(path + QStringLiteral("/components")).exists()) {
                    return failed(QStringLiteral("%1 is no library").arg(path));
                }
                const auto library = bl::board::Library::read(path);
                if (name.isEmpty()) {
                    issues = bl::board::checkLibrary(*library);
                } else if (const auto part = library->find(name)) {
                    issues = bl::board::checkPart(library->whole(*part));
                } else {
                    return failed(QStringLiteral("the library has no component called %1").arg(name));
                }
            } else {
                bl::python::HeadlessHost host;
                QString error;
                const auto* doc = qobject_cast<bl::board::BoardDocument*>(host.open(path, &error));
                if (!doc) {
                    return failed(error.isEmpty() ? QStringLiteral("%1 is no board").arg(path) : error);
                }
                const auto& design = doc->design();
                if (name.isEmpty()) {
                    issues = bl::board::checkCopies(design);
                } else if (const auto part = design.parts.value(name)) {
                    issues = bl::board::checkPart(bl::board::wholePart(design, *part));
                } else {
                    return failed(QStringLiteral("the board has no component called %1").arg(name));
                }
            }
            for (const auto& issue : std::as_const(issues)) {
                print(QStringLiteral("%1 | %2 | %3 | %4\n").arg(issue.part, issue.area, issue.item, issue.reason));
            }
            return issues.isEmpty() ? 0 : 3;
        } catch (const std::exception& e) {
            return failed(QString::fromUtf8(e.what()));
        }
    }
    if (verb == QLatin1String("report")) {
        QCommandLineParser parser;
        parser.addOption({QStringLiteral("csv"), QStringLiteral("Write a wiring report."), QStringLiteral("path")});
        if (!parser.parse(QStringList{"blcli"} + arguments)) return wrongUse(parser.errorText());
        const auto args = parser.positionalArguments();
        const auto out = parser.value("csv");
        if (args.size() != 2 || out.isEmpty()) return wrongUse("Use report project.blelec wires --csv out.csv");
        if (QFileInfo(args[0]) == QFileInfo(out)) return wrongUse("Choose a separate CSV file.");
        bl::python::HeadlessHost host;
        QString error;
        auto* d = qobject_cast<bl::electrical::WiringDocument*>(host.open(QFileInfo(args[0]).absoluteFilePath(), &error));
        if (!d) return failed(error.isEmpty() ? QStringLiteral("Choose a wiring project.") : error);
        try {
            const auto& p = d->project();
            const auto spec = reportSpec(p, args[1]);
            bl::electrical::writeReport(reportRows(p, spec, cutLengths(p, host.cache(), {})), out);
            return 0;
        } catch (const std::exception& e) {
            return failed(QString::fromUtf8(e.what()));
        }
    }
    if (verb == QLatin1String("gerber")) {
        QCommandLineParser parser;
        parser.addOption({QStringLiteral("picture"), QStringLiteral("Save the visible layers."), QStringLiteral("path")});
        if (!parser.parse(QStringList{"blcli"} + arguments)) return wrongUse(parser.errorText());
        if (parser.positionalArguments().isEmpty()) return wrongUse(QStringLiteral("gerber needs at least one file."));
        try {
            const auto view = bl::board::openGerber(parser.positionalArguments());
            print(view->summary() + '\n');
            if (parser.isSet("picture")) view->picture(parser.value("picture"));
            return 0;
        } catch (const std::exception& e) {
            print(QString::fromUtf8(e.what()) + '\n', true);
            return 1;
        }
    }
    if (verb == QLatin1String("run")) {
        if (arguments.isEmpty()) {
            return wrongUse(QStringLiteral("run needs a script."));
        }
        QStringList params; // --param name=value before the script
        while (!arguments.isEmpty() && arguments.front() == QLatin1String("--param")) {
            arguments.removeFirst();
            if (arguments.isEmpty() || arguments.front().indexOf(QLatin1Char('=')) <= 0) {
                return wrongUse(QStringLiteral("--param takes name=value."));
            }
            params << arguments.takeFirst();
        }
        if (arguments.isEmpty()) {
            return wrongUse(QStringLiteral("run needs a script."));
        }
        const QString script = arguments.takeFirst();
        return bl::python::runHeadless(script, arguments, params);
    }
    if (verb == QLatin1String("mcp")) {
        if (!arguments.isEmpty()) {
            return wrongUse(QStringLiteral("mcp takes nothing more."));
        }
        bl::mcp::AutoBackend backend; // the window when BrokenLiquid is open
        bl::mcp::Server server(backend, bl::mcp::pythonReference());
        const int code = bl::mcp::serveStdio(server);
        backend.end();
        return code;
    }

    QCommandLineParser cli;
    const QCommandLineOption quality(QStringLiteral("quality"), {}, QStringLiteral("q"));
    const QCommandLineOption tolerance(QStringLiteral("tolerance"), {}, QStringLiteral("mm"));
    const QCommandLineOption standard(QStringLiteral("standard"), {}, QStringLiteral("s"));
    const QCommandLineOption sheet(QStringLiteral("sheet"), {}, QStringLiteral("paper"));
    const QCommandLineOption material(QStringLiteral("material"), {}, QStringLiteral("name"));
    const QCommandLineOption param(QStringLiteral("param"), {}, QStringLiteral("name=value"));
    const QCommandLineOption text(QStringLiteral("text"));
    const QCommandLineOption pages(QStringLiteral("pages"), {}, QStringLiteral("list")), colour(QStringLiteral("colour"));
    const QCommandLineOption selfContained(QStringLiteral("self-contained"));
    const QCommandLineOption plate(QStringLiteral("plate-only")), copper(QStringLiteral("copper")), bare(QStringLiteral("unplated"));
    const QCommandLineOption height(QStringLiteral("min-height"), {}, QStringLiteral("mm"), QStringLiteral("0"));
    const QCommandLineOption clearance(QStringLiteral("clearance"), {}, QStringLiteral("mm"), QStringLiteral("0"));
    const QCommandLineOption housing(QStringLiteral("housing"), {}, QStringLiteral("file"));
    const QCommandLineOption errors(QStringLiteral("errors"));
    if (verb == QLatin1String("convert")) {
        cli.addOptions({quality, tolerance, param, text, pages, colour, plate, copper, bare, height});
    } else if (verb == QLatin1String("check-files")) {
    } else if (verb == QLatin1String("check-circuit") || verb == QLatin1String("check-wiring")) {
        cli.addOption(errors);
    } else if (verb == QLatin1String("check-board")) {
        cli.addOptions({clearance, housing});
    } else if (verb == QLatin1String("drawing")) {
        cli.addOptions({standard, sheet});
    } else if (verb == QLatin1String("massprops")) {
        cli.addOptions({material, param});
    } else if (verb == QLatin1String("info")) {
        cli.addOptions({param, selfContained});
    } else {
        return wrongUse(QStringLiteral("it has no command %1.").arg(verb));
    }
    if (!cli.parse(QStringList{QStringLiteral("blcli")} + arguments)) {
        return wrongUse(cli.errorText());
    }
    QStringList files = cli.positionalArguments();
    const bool compares = verb == QLatin1String("check-files");
    const bool two = compares || verb == QLatin1String("convert") || verb == QLatin1String("drawing");
    if (files.size() != (two ? 2 : 1)) {
        return wrongUse(compares ? QStringLiteral("%1 needs a board and its files: a folder, a ZIP file or a file.").arg(verb)
                        : two ? QStringLiteral("%1 needs two files: what to read and what to write.").arg(verb)
                            : QStringLiteral("%1 needs one file.").arg(verb));
    }
    for (QString& f : files) {
        f = QDir::cleanPath(QFileInfo(f).absoluteFilePath());
    }
    if (!QFileInfo::exists(files.front())) {
        return failed(QStringLiteral("%1 does not exist.").arg(QDir::toNativeSeparators(files.front())));
    }
    if (compares) {
        bl::python::HeadlessHost host;
        QString error;
        auto* board = qobject_cast<bl::board::BoardDocument*>(host.open(files.front(), &error));
        if (!board) return failed(error.isEmpty() ? QStringLiteral("Choose a board design.") : error);
        try {
            if (const QString why = board->copper().whyNotReady(); !why.isEmpty()) return failed(why);
            const auto read = bl::board::boardFilesIn({files[1]});
            const auto report = bl::board::FileCheck(board->design(), {.made = bl::board::madeOf(read)}).of(read);
            for (const auto& f : report.findings) {
                print(QStringLiteral("%1 | %2 | %3\n").arg(QString::fromLatin1(bl::board::keyOf(f.weight)), QString::fromLatin1(bl::board::keyOf(f.fault)), f.text));
            }
            for (const QString& name : report.others) print(QStringLiteral("not compared: %1\n").arg(name));
            print(bl::board::summaryOf(report) + QLatin1Char('\n'));
            return report.findings.isEmpty() ? 0 : 3;
        } catch (const std::exception& e) {
            return failed(QString::fromUtf8(e.what()));
        }
    }
    if (verb == QLatin1String("check-circuit")) {
        bl::python::HeadlessHost host;
        QString error;
        const auto* board = qobject_cast<bl::board::BoardDocument*>(host.open(files.front(), &error));
        if (!board) return failed(error.isEmpty() ? QStringLiteral("Choose a board design.") : error);
        QList<bl::board::CircuitFinding> found = board->circuitFindings();
        const bool only = cli.isSet(errors);
        found.removeIf([only](const auto& f) { return !f.ignored.isEmpty() || (only && f.weight != bl::board::FindingWeight::Error); });
        for (const auto& f : std::as_const(found)) {
            print(QStringLiteral("%1 | %2 | %3\n").arg(QString::fromLatin1(bl::board::keyOf(f.weight)), QString::fromLatin1(bl::board::keyOf(f.fault)), f.text));
        }
        print(bl::board::summaryOf(found) + QLatin1Char('\n'));
        return found.isEmpty() ? 0 : 3;
    }
    if (verb == QLatin1String("check-wiring")) {
        namespace el = bl::electrical;
        bl::python::HeadlessHost host;
        QString error;
        auto* wiring = qobject_cast<el::WiringDocument*>(host.open(files.front(), &error));
        if (!wiring) return failed(error.isEmpty() ? QStringLiteral("Choose a wiring project.") : error);
        wiring->lookAtBoards();
        auto found = el::wiringFindings(*wiring, el::fitOf(wiring->project(), host.cache(), host.documents()));
        const bool only = cli.isSet(errors);
        found.removeIf([only](const auto& f) { return !f.ignored.isEmpty() || (only && f.weight != el::FindingWeight::Error); });
        for (const auto& f : std::as_const(found)) {
            print(QStringLiteral("%1 | %2 | %3\n").arg(QString::fromLatin1(el::keyOf(f.weight)), QString::fromLatin1(el::keyOf(f.fault)), f.text));
        }
        print(el::summaryOf(found) + QLatin1Char('\n'));
        return found.isEmpty() ? 0 : 3;
    }
    if (verb == QLatin1String("check-board")) {
        bool ok = false;
        const double gap = cli.value(clearance).toDouble(&ok);
        if (!ok || !std::isfinite(gap) || gap < 0) return wrongUse(QStringLiteral("Give a clearance of zero or more in mm."));
        bl::python::HeadlessHost host;
        QString error;
        auto* board = qobject_cast<bl::board::BoardDocument*>(host.open(files.front(), &error));
        if (!board) return failed(error.isEmpty() ? QStringLiteral("Choose a board design.") : error);
        try {
            int count = 0;
            for (const auto& hit : bl::board::checkFit(*board, gap, cli.value(housing))) {
                if (hit.reason.isEmpty()) {
                    ++count;
                    print(hit.text + QLatin1Char('\n'));
                } else {
                    print(QStringLiteral("%1 Ignored: %2\n").arg(hit.text, hit.reason));
                }
            }
            print(QStringLiteral("%1 3D problem(s)\n").arg(count));
            return count ? 3 : 0;
        } catch (const std::exception& e) {
            return failed(QString::fromUtf8(e.what()));
        }
    }
    if (cli.isSet(param)) {
        g_params = cli.values(param);
    }
    if (verb == QLatin1String("convert")) {
        g_circuit = {cli.value(pages), cli.isSet(colour)};
        if ((cli.isSet(pages) || cli.isSet(colour)) && !(files[0].endsWith(QLatin1String(".blpcb"), Qt::CaseInsensitive) && isSheet(files[1]))) {
            return wrongUse(QStringLiteral("--pages and --colour are for circuits: a .blpcb file to .pdf, .dxf, .svg or .png."));
        }
        const std::optional<bl::kernel::ExportOptions> options = meshOptions(cli);
        if (!options || !optionsFit(cli, files[1])) return 2;
        bool ok = false;
        const double minimum = cli.value(height).toDouble(&ok);
        if (!ok || !std::isfinite(minimum) || minimum < 0) return wrongUse(QStringLiteral("Give a minimum height of zero or more in mm."));
        if ((cli.isSet(plate) || cli.isSet(copper) || cli.isSet(bare) || cli.isSet(height)) &&
            (!bl::kernel::exportFormatFor(files[1].toStdWString()) ||
             !QStringList{"blpcb", "blasm"}.contains(QFileInfo(files[0]).suffix().toLower()))) {
            return wrongUse(QStringLiteral("Board options need a board or assembly and a 3D output file."));
        }
        try {
            return convert(files[0], files[1], *options, cli.isSet(text),
                           {!cli.isSet(plate), cli.isSet(copper), !cli.isSet(bare), minimum});
        } catch (const std::exception& e) {
            return failed(QString::fromUtf8(e.what()));
        }
    }
    if (verb == QLatin1String("drawing")) {
        return makeDrawing(files[0], files[1], cli.value(standard), cli.value(sheet));
    }
    if (verb == QLatin1String("massprops")) {
        return massProperties(files[0], cli.value(material));
    }
    return info(files[0], cli.isSet(selfContained));
}
