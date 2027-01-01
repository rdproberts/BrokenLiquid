// Scripts (PLAN.md 6.11): run through the interpreter the way the app and blcli run them.

#include "bench/Acceptance.h"
#include "assembly/AssemblyFile.h"
#include "doc/PartFile.h"
#include "drawing/DrawingFile.h"
#include "python/Host.h"
#include "python/Interpreter.h"

#include <gtest/gtest.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTextStream>

#include <atomic>
#include <cmath>
#include <numbers>

using namespace bl;
using python::Interpreter;

namespace {

// One interpreter for all of them, as in the app.
class Python : public testing::Test {
protected:
    static void SetUpTestSuite() {
        if (!QCoreApplication::instance()) { // drawings are painted
            static int argc = 1;
            static char name[] = "bl_tests";
            static char* argv[] = {name, nullptr};
            new QGuiApplication(argc, argv);
        }
        Interpreter& python = Interpreter::instance();
        python.setOutput([](const QString& text, bool error) { (error ? s_errors : s_output) += text; });
        QString error;
        ASSERT_TRUE(python.start(&error)) << error.toStdString();
    }
    void SetUp() override {
        Interpreter::instance().setHost(&host);
        s_output.clear();
        s_errors.clear();
        ASSERT_TRUE(folder.isValid());
    }
    void TearDown() override { Interpreter::instance().setHost(nullptr); }

    // Runs a script with FOLDER set; its output.
    QString run(const QString& script, int expected = 0) {
        s_output.clear();
        s_errors.clear();
        const QString text = QStringLiteral("import brokenliquid as bl\nFOLDER = r'%1/'\n").arg(folder.path()) + script;
        EXPECT_EQ(Interpreter::instance().runText(text), expected) << s_errors.toStdString();
        return s_output;
    }
    QString write(const QString& name, const QByteArray& text) {
        const QString path = folder.filePath(name);
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        EXPECT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(text);
        return path;
    }

    QTemporaryDir folder;
    python::HeadlessHost host;
    static inline QString s_output, s_errors;
};

class PythonAcceptance : public Python, public testing::WithParamInterface<const char*> {};

TEST_P(PythonAcceptance, Phase8) {
    QFile script(QStringLiteral(BL_ACCEPTANCE_DIR "/%1.py").arg(QLatin1String(GetParam())));
    ASSERT_TRUE(script.open(QIODevice::ReadOnly));
    EXPECT_FALSE(run(QString::fromUtf8(script.readAll())).trimmed().isEmpty());
}
INSTANTIATE_TEST_SUITE_P(Boards, PythonAcceptance, testing::Values("controller"),
                         [](const auto& info) { return std::string(info.param); });
INSTANTIATE_TEST_SUITE_P(Models, PythonAcceptance, testing::ValuesIn(bench::acceptanceNames),
                         [](const auto& info) { return std::string(info.param); });

// Small cases, by subject: every case_ function of the files in tests/cases, with common.py in front. One that takes
// long is a slow_case_ function: a test of its own (`drawing_slow_...`), so that the others need not wait for it.
class PythonCases : public Python, public testing::WithParamInterface<std::string> {
public:
    static std::vector<std::string> files() {
        std::vector<std::string> names;
        for (const QString& name : QDir(QStringLiteral(BL_CASES_DIR)).entryList({QStringLiteral("*.py")}, QDir::Files, QDir::Name)) {
            if (name == QLatin1String("common.py")) {
                continue;
            }
            names.push_back(QFileInfo(name).baseName().toStdString());
            QFile file(QStringLiteral(BL_CASES_DIR "/") + name);
            if (file.open(QIODevice::ReadOnly)) {
                static const QRegularExpression slow(QStringLiteral("^def slow_case_(\\w+)"), QRegularExpression::MultilineOption);
                for (auto it = slow.globalMatch(QString::fromUtf8(file.readAll())); it.hasNext();) {
                    names.push_back(QFileInfo(name).baseName().toStdString() + "_slow_" + it.next().captured(1).toStdString());
                }
            }
        }
        return names;
    }
};

TEST_P(PythonCases, Pass) {
    QString script;
    const std::string param = GetParam();
    const std::size_t slow = param.find("_slow_");
    const std::string subject = param.substr(0, slow);
    const std::string only = slow == std::string::npos ? "case_" : "slow_case_" + param.substr(slow + 6);
    for (const std::string& name : {std::string("common"), subject}) {
        QFile file(QStringLiteral(BL_CASES_DIR "/%1.py").arg(QString::fromStdString(name)));
        ASSERT_TRUE(file.open(QIODevice::ReadOnly));
        script += QString::fromUtf8(file.readAll()) + QLatin1Char('\n');
    }
    const QString output = run(script + QStringLiteral(R"(
import traceback
failed = []
for name, case in list(globals().items()):
    if name.startswith("%1"):
        try:
            case()
        except Exception:
            failed.append(name)
            print(name, traceback.format_exc())
print(len(failed) or "all", "failed" if failed else "passed")
)").arg(QString::fromStdString(only)));
    EXPECT_TRUE(output.endsWith(QLatin1String("all passed\n"))) << output.toStdString();
}
INSTANTIATE_TEST_SUITE_P(Subjects, PythonCases, testing::ValuesIn(PythonCases::files()),
                         [](const auto& info) { return info.param; });

TEST_F(Python, BasicComponents) {
    run(QStringLiteral(R"(
import os, runpy
os.environ["APPDATA"] = os.environ["XDG_CONFIG_HOME"] = FOLDER
runpy.run_path(r"%1/../../tools/starter_library.py")["build"](check=True)
library = bl.libraries()[0]
count = 0
for name in library.parts:
    part = library.part(name)
    if part.footprints:
        assert not part.problems and not part.built, name
        board = bl.new_board()
        page = board.page(1)
        placed = page.place(part, at=(50, 50))
        if name == "Push button 6 mm":
            page.label("GND", at=placed.pins["1"])
        pads = board.place(placed.reference, at=(20, 20)).pads
        assert pads, name
        if name == "Push button 6 mm":
            assert {p.number for p in pads if p.net == "GND"} == {"1", "2"}
        count += 1
assert count >= 100
# The parts of the USB controller, before values and routing.
parts_list = ["PIC16F1455 SOIC-14", "USB-B receptacle", "USBLC6-2SC6 SOT23-6", "Fuse 1206",
             "Ferrite bead 0603 40 ohm", "TMP75 SOIC-8", "24LC256 SOIC-8", "Header 1x5", "Header 1x8",
             "LED red 0603", "LED green 0603", "LED blue 0603"]
parts_list += 2 * ["Push button 6 mm", "PH 4 way 2 mm", "Test point pin"]
parts_list += 4 * ["Mounting hole M3 spacer"] + 10 * ["Resistor 0603"] + 8 * ["Capacitor 0603"]
assert len(parts_list) == 40
board = bl.new_board()
page = board.page(1)
for i, name in enumerate(parts_list):
    placed = page.place(library.part(name), at=(50 + 80 * (i % 4), 50 + 80 * (i // 4)))
    if name == "USB-B receptacle":
        page.label("SHELL", at=placed.pins["5"])
    pads = board.place(placed.reference, at=(20 + 24 * (i % 8), 20 + 32 * (i // 8))).pads
    if name == "USB-B receptacle":
        assert {p.number for p in pads if p.net == "SHELL"} == {"5", "6"}
assert library.part("PH 4 way 2 mm").electrical["mating_number"] == "PHR-4"
for query, wanted in [("10k", "Resistor 0603"), ("led red", "LED red 0603"), ("header 2x5", "Header 2x5")]:
    assert wanted in [p.name for p in bl.find_parts(query)], query
)").arg(QStringLiteral(BL_CASES_DIR)));
}

TEST_F(Python, MakeAComponent) {
    run(QStringLiteral(R"guide(
from pathlib import Path
guide = Path(r"%1/../../resources/help/component.md").read_text(encoding="utf-8")
sample = guide.split("```python")[1].split("```")[0]
assert "SOIC-8" in bl.starter_packages()
trial = bl.add_library(FOLDER + "trial", name="Trial")
try:
    assert sample.count("item.save()") == 1
    exec(sample.replace("item.save()", "item.save(trial)"))
    saved = trial.part("TL072D")
    assert saved.footprints == ["SOIC-8"] and not saved.problems
    placed = bl.new_board().page(1).place(saved, at=(50, 50))
    assert sorted(placed.pins) == list("12345678")
    saved.add_footprint(package="SOIC-8-SN")
    saved.save(trial)
    import json
    fp = Path(trial.folder) / "footprints/SOIC-8-SN.json"
    pads = json.loads(fp.read_text(encoding="utf-8"))["pads"]
    assert len(pads) == 8 and all(p["size"] == [1.55, .60] for p in pads)
    try:
        saved.add_footprint(package="SOIC-unknown")
        assert False
    except bl.Error:
        assert saved.footprints == ["SOIC-8", "SOIC-8-SN"]
finally:
    trial.remove()
)guide").arg(QStringLiteral(BL_CASES_DIR)));
}

// The example of PLAN.md 6.11 and docs/PYTHON.md.
const char* const kPlate = R"(
part = bl.new_part(units="mm")
sk = part.sketch(on="Front")
rect = sk.rectangle_center((0, 0), width=100, height=60)
base = part.extrude(sk, depth=20)
part.fillet(base.edges(parallel_to="Z"), radius=5)
part.hole(face=base.end_cap, kind="counterbore", size="M6",
          positions=[(-35, -20), (35, -20), (-35, 20), (35, 20)])
)";

} // namespace

TEST_F(Python, MateTargets) {
    run(QStringLiteral(R"(
p = bl.new_part()
p.box(10, 10, 10)
pin = p.reference_point((2, 3, 4), name="Pin")
p.coordinate_system(pin, name="Plug")
p.coordinate_system(x="Y", name="Socket")
p.save(FOLDER + "plug.blpart")
a = bl.new_assembly()
x = a.insert(p, fixed=True)
y = a.insert(p, at=(20, 0, 0))
a.mate("coincident", x.coordinate_system("Socket"), y.coordinate_system("Plug"))
assert y.freedom == 0
assert max(map(abs, y.to_assembly((2, 3, 4)))) < 1e-5
a.undo()
assert y.freedom == 6
a.redo()
assert y.freedom == 0
for name in ("origin", "x", "y", "z", "xy", "yz", "zx"):
    x.coordinate_system("Plug", name)
try:
    x.coordinate_system("Plug", "bad")
    assert False
except bl.Error:
    pass
a.save(FOLDER + "pair.blasm")
edit = a.new_part(FOLDER + "board.blpart", on=x.coordinate_system("Socket", "yz"))
edit.sketch(x.reference_point("Pin"))
assert len(edit.part.external_references) == 2
assert len(edit.part.external_references[0]["path"]) == 1
edit.finish()
job = bl.new_assembly()
pair = job.insert(FOLDER + "pair.blasm", fixed=True)
nested = job.new_part(FOLDER + "nested.blpart", on=pair.faces()[0])
assert len(nested.part.external_references[0]["path"]) == 2
nested.finish()
)"));
    const auto loaded = assembly::loadAssembly(folder.filePath(QStringLiteral("pair.blasm")));
    ASSERT_TRUE(loaded.ok);
    ASSERT_EQ(loaded.model.mates.size(), 1u);
    EXPECT_EQ(loaded.model.mates.front().refs[0].datum.element, "frame");
}

TEST_F(Python, ConnectionPoints) {
    run(QStringLiteral(R"(
p = bl.new_part()
p.box(30, 10, 8)
top = p.faces(normal="+Z")[0]
c = p.connection_point((-8.89, -1.27, 8), "Z", last=(8.89, 1.27, 8), per_row=8, rows=2, numbering="zigzag",
                       pins=["GND", {"name": "5V", "signal": "SUPPLY"}], name="J1")
assert c.type == "connection" and c.state == "ok"
j1, = p.connections
assert j1.name == "J1" and j1.kind == "pins" and j1.direction == (0, 0, 1) and j1.up == (0, 1, 0)
assert [pin.number for pin in j1.pins] == [str(i) for i in range(1, 17)]
assert max(abs(a - b) for a, b in zip(j1.pins[1].position, (-8.89, 1.27, 8))) < 1e-6
assert max(abs(a - b) for a, b in zip(j1.pins[2].position, (-6.35, -1.27, 8))) < 1e-6
assert j1.pins[0].name == "GND" and j1.pins[1].signal == "SUPPLY"
p.set_pins(c, ["A", "B"])
assert p.connections[0].pins[1].name == "B" and p.connections[0].pins[1].signal == ""
p.undo()
assert p.connections[0].pins[1].name == "5V"
p.set_value("J1.PinsPerRow", 4)
assert len(p.connections[0].pins) == 8

one = p.connection_point(top)               # follows the face, out of it
assert p.connections[1].direction == (0, 0, 1) and one.name == "Connection2"
hole = p.sketch(top)
hole.circle((10, 0), 2)
p.cut(hole, reverse=True)
rim = [e for e in p.edges() if abs(e.length - 2 * 3.14159265 * 2) < 1e-3][0]
clip = p.clip_point(rim, name="P-clip")
k = p.connections[2]
assert k.kind == "clip" and abs(k.largest - 4) < 1e-6 and k.pins == [] and clip.state == "ok"
for bad in (dict(at=(0, 0, 0), last=(1, 0, 0)), dict(at=(0, 0, 0), per_row=3), dict(at=(0, 0, 0), numbering="odd"),
            dict(at=(0, 0, 0), direction="Z", up="Z"), dict(at=(0, 0, 0), pins=[{"colour": "red"}])):
    try:
        p.connection_point(**bad)
        assert False, bad
    except bl.Error:
        pass
assert len(p.connections) == 3
p.save(FOLDER + "plug.blpart")
again = bl.open(FOLDER + "plug.blpart")
assert [x.name for x in again.connections] == ["J1", "Connection2", "P-clip"]

a = bl.new_assembly()
x = a.insert(p, fixed=True)
y = a.insert(p, at=(50, 0, 0))
a.mate("coincident", x.coordinate_system("J1"), y.coordinate_system("P-clip"))
assert y.freedom == 0
)"));
}

TEST_F(Python, EditInContext) {
    run(QStringLiteral(R"(
p = bl.new_part()
p.box(40,30,5)
p.save(FOLDER + 'base.blpart')
a = bl.new_assembly()
base = a.insert(p, at=(7,10,3), fixed=True)
stop = a.insert(p, at=(7,10,20), fixed=True)
top = base.faces(normal='Z')[0]
edit = a.new_part(FOLDER + 'lid.blpart', on=top)
lid = edit.part
s = lid.sketches[0]
assert len(edit.project(s, top.edges(), offset=1)) == 4
e = edit.extrude(s, up_to=stop.faces(normal='-Z')[0])
assert abs(lid.volume - 42*32*12) < 1e-5, lid.volume
assert len(lid.external_references) == 3
p.set_value('Box1.Width', 50)
assert abs(lid.volume - 52*32*12) < 1e-5, lid.volume
lid.freeze_all_references()
p.set_value('Box1.Height', 8)
assert abs(lid.volume - 52*32*12) < 1e-5
lid.freeze_all_references(False)
assert abs(lid.volume - 52*32*9) < 1e-5, lid.volume
lid.save(FOLDER + 'lid.blpart')
edit.finish()
other = a.edit_part(base)
other.sketch(a.components[-1].plane('Front'))
assert len(p.external_references) == 1
p.undo()
try:
    other.sketch(stop.plane('Front'))
    assert False
except bl.Error as exc:
    assert 'circular' in str(exc)
assert not p.external_references
other.finish()
again = a.edit_part(a.components[-1])
key = lid.external_references[-1]['id']
lid.freeze_reference(key)
assert lid.external_references[-1]['frozen']
lid.break_reference(key)
assert len(lid.external_references) == 2
lid.undo()
assert len(lid.external_references) == 3
again.finish()
plane = a.new_part(FOLDER + 'on-plane.blpart', on=base.plane('Top'))
assert len(plane.part.sketches) == 1
plane.finish()
p.save()
a.save(FOLDER + 'stack.blasm')
a.close()
assert all(r['state'] == 'Out of context' or r['frozen'] for r in lid.external_references)
lid.close()
standalone = bl.open(FOLDER + 'lid.blpart')
assert abs(standalone.volume - 52*32*9) < 1e-5, standalone.volume
assert all(r['state'] == 'Out of context' for r in standalone.external_references)
reopened = bl.open(FOLDER + 'stack.blasm')
p.set_value('Box1.Width', 60)
assert abs(standalone.volume - 62*32*9) < 1e-5, standalone.volume
)"));
}

TEST_F(Python, CircuitBoards) {
    run(QStringLiteral(R"(
b = bl.new_board()
assert isinstance(b, bl.Board) and [p.name for p in b.pages] == ["Page 1"] and b.components == []
page = b.page(1)
r1 = page.place("resistor", at=(50, 80), value="10k", footprint="0603")
r2 = page.place("resistor", at=(90, 80), value="4k7", turns=1)
c1 = page.place("capacitor", at=(130, 80), reference="C7")
assert [c.reference for c in b.components] == ["R1", "R2", "C7"] and r1.footprint == "0603"
page.wire(r1.pins["2"], (r2.pins["1"][0], r1.pins["2"][1]), r2.pins["1"])
page.label("MID", at=r1.pins["2"])
page.supply("GND", at=r2.pins["2"], symbol="ground")
assert sorted(b.net("MID").pins) == [("R1", "2"), ("R2", "1")]
assert ("C7", "1") in b.open_pins and ("R1", "1") in b.open_pins
page.no_connect(c1.pins["1"])
assert ("C7", "1") not in b.open_pins

more = b.add_page("Supply")
r3 = more.place("resistor", at=(20.1, 40.2))          # rounded to the grid
more.supply("GND", at=r3.pins["1"], symbol="ground")
assert sorted(b.net("GND").pins) == [("R2", "2"), ("R3", "1")]
r3.value = "0"
assert b.component("R3").value == "0" and b.page("Supply").name == "Supply"
b.undo()
assert r3.value == ""
r3.remove()
assert len(b.components) == 3 and len(b.net("GND").pins) == 1

for wrong in (lambda: page.place("no such thing", at=(0, 0)), lambda: page.wire((0, 0)), lambda: page.supply("X", (0, 0), symbol="resistor"),
              lambda: page.place("ground", (0, 0)), lambda: page.place("resistor", (1e9, 0)), lambda: b.page(7), lambda: b.net("?"),
              lambda: page.place("resistor", (0, 0), unit=2), lambda: r3.value):
    try:
        wrong()
        assert False
    except bl.Error:
        pass
nets = [(n.name, n.pins) for n in b.nets]
b.save(FOLDER + "one.blpcb")
b.save(FOLDER + "text", text=True)
assert open(FOLDER + "text.blpcb").read(1) == "{"
for name in "one.blpcb", "text.blpcb":
    again = bl.open(FOLDER + name)
    assert [(n.name, n.pins) for n in again.nets] == nets
    assert [c.value for c in again.components] == ["10k", "4k7", ""]
assert "resistor" in bl.standard_symbols()
)"));
}

TEST_F(Python, CircuitBoardsLaidOut) {
    run(QStringLiteral(R"(
b = bl.new_board()
page = b.page(1)
r1 = page.place("resistor", at=(50, 80), footprint="0603")
r2 = page.place("resistor", at=(90, 80), footprint="0603")
page.wire(r1.pins["2"], r2.pins["1"])
page.label("MID", at=r1.pins["2"])
assert b.waiting == ["R1", "R2"] and b.copper_layers == ["top-copper", "bottom-copper"] and abs(b.thickness - 1.6) < 1e-9
b.add_footprint({"name": "0603", "pads": [
    {"number": "1", "shape": "rectangle", "at": [-0.8, 0], "size": [0.8, 0.9]},
    {"number": "2", "shape": "rectangle", "at": [0.8, 0], "size": [0.8, 0.9]}]})
assert b.footprints == ["0603"]
assert b.origin == (0, 0)
b.origin = (5, 2.5)
assert b.origin == (5, 2.5)
p1 = b.place("R1", at=(10, 10))
p2 = b.place("R2", at=(20, 10), side="bottom", angle=90)
assert b.waiting == [] and [p.reference for p in b.placements] == ["R1", "R2"]
assert p1.pads[1].at == (10.8, 10) and p1.pads[1].net == "MID" and p2.pads[0].side == "bottom"
end = p2.pads[0].at
line, = b.open_connections
assert line.net == "MID" and abs(line.length - ((end[0] - 10.8)**2 + (end[1] - 10)**2)**0.5) < 1e-6
b.track("MID", [(10.8, 10), (15, 10), end], width=0.3)     # on the other side than R2
assert len(b.tracks) == 2 and b.open_connections[0].length == 0
b.via("MID", end)
assert b.open_connections == []
b.track("MID", [(0, 0), (5, 5)], over=(4, 1), layer="bottom-copper")
b.area("MID", [(0, 0), (30, 0), (30, 20)], layer="bottom-copper")
assert len(b.areas) == 1 and len(b.vias) == 1
b.undo()
assert b.areas == []
b.redo()
for wrong in (lambda: b.track("X", [(0, 0), (1, 1)]), lambda: b.track("MID", [(0, 0), (1, 1)], layer="inner-1"), lambda: b.via("MID", (0, 0), hole=0.7),
              lambda: b.place("R9", (0, 0)), lambda: b.place("R1", (900, 0)), lambda: b.area("MID", [(0, 0)]),
              lambda: b.add_footprint({"name": "x", "pads": [{"shape": "star", "at": [0, 0]}]})):
    try:
        wrong()
        assert False
    except bl.Error:
        pass
b.save(FOLDER + "laid.blpcb")
b.close()
b = bl.open(FOLDER + "laid.blpcb")
assert len(b.areas) == 1 and len(b.tracks) == 3 and b.open_connections == [] and b.placement("R2").angle == 90
b.component("R2").remove()
assert [p.reference for p in b.placements] == ["R1", "R2"] # it stays on the board until that is asked for
assert ("gone", "R2") in [(d.kind, d.reference) for d in b.compare_with_schematic()]
b.update_from_schematic()
assert [p.reference for p in b.placements] == ["R1"]
)"));
}

TEST_F(Python, Configurations) {
    run(QStringLiteral(R"(
p = bl.new_part()
p.box(40,30,5)
assert p.configurations == {'Default': {}}
p.properties = {'Stock': 'Base'}
p.add_configuration('Blank', {'suppress:Box1': True, 'property:Stock': 'Blank', 'material': 'Aluminium 6061'})
p.active_configuration = 'Blank'
assert p.features[0].suppressed and p.properties['Stock'] == 'Blank'
p.features[0].suppressed = False
p.properties = {'Stock': 'Block'}
p.material = 'Aluminium 7075'
p.active_configuration = 'Default'
assert p.properties['Stock'] == 'Base' and not p.material
p.active_configuration = 'Blank'
assert not p.features[0].suppressed and p.properties['Stock'] == 'Block'
assert p.material == 'Aluminium 7075'
p.active_configuration = 'Default'
p.delete_configuration('Blank')
p.add_configuration('Tall', {'Box1.Height': 10})
p.add_configuration('Thin', {'Box1.Height': '2mm'})
p.active_configuration = 'Tall'
assert p.values['Box1.Height'] == 10
p.set_value('Box1.Width', 55)
p.set_value('Box1.Height', 11)
p.active_configuration = 'Default'
assert p.values['Box1.Height'] == 5 and p.values['Box1.Width'] == 55
p.undo()
assert p.active_configuration == 'Tall' and p.values['Box1.Height'] == 11
p.export_configurations(FOLDER + 'rows.csv')
table = p.configurations
p.delete_configuration('Tall')
assert p.active_configuration == 'Default'
p.import_configurations(FOLDER + 'rows.csv')
assert p.configurations == table
for csv in ['Configuration,Box1.Width,Box1.Width\nWide,40,50', 'Configuration\n"unfinished',
            'Configuration,Box1.Height\nBad,-1', 'Configuration\nSame\nSame']:
    with open(FOLDER + 'invalid.csv', 'w', encoding='utf-8') as out:
        out.write(csv)
    try:
        p.import_configurations(FOLDER + 'invalid.csv')
        assert False
    except bl.Error:
        assert p.configurations == table
for change in [lambda: p.add_configuration('Tall'), lambda: p.add_configuration(''),
               lambda: p.set_configuration('Thin', {'Box1.Unknown': 1}),
               lambda: p.add_configuration('Bad', {'suppress:Box1': 'maybe'}),
               lambda: setattr(p, 'active_configuration', 'Missing')]:
    try:
        change()
        assert False
    except bl.Error:
        assert p.configurations == table and p.active_configuration == 'Default'
p.set_configuration('Thin', {'Box1.Height': 3})
p.active_configuration = 'Thin'
p.save(FOLDER + 'base.blpart')
q = bl.open(FOLDER + 'base.blpart')
assert q.values['Box1.Height'] == 3
a = bl.new_assembly()
x = a.insert(q)
y = a.insert(q, at=(100,0,0))
x.configuration = 'Tall'
y.configuration = 'Default'
d = bl.new_drawing()
v = d.view(q)
v.configuration = 'Tall'
for obj in [x, v]:
    try:
        obj.configuration = 'Missing'
        assert False
    except bl.Error:
        assert obj.configuration == 'Tall'
assert y.configuration == 'Default' and q.active_configuration == 'Thin'
)"));
}

TEST_F(Python, Rendering) {
    run(QStringLiteral(R"(
p = bl.new_part()
box = p.box(10,20,30)
assert 'Glass' in bl.appearance_presets()
p.set_appearance('Brass')
p.set_appearance('Rubber', p.bodies[0])
p.set_appearance({'color':'#005577', 'roughness':0.3, 'emission':2}, box.end_cap)
assert p.appearance(box.end_cap)['emission'] == 2
assert p.appearance(p.bodies[0])['roughness'] > 0.7
assert p.appearance()['metalness'] > 0.8
p.undo()
assert p.appearance(box.end_cap) is None
p.redo()
p.scene = dict(environment='dark', ground=True, lights=[dict(type='spot', position=[1,2,3])],
               cameras=[dict(name='View',eye=[30,20,10])], camera='View')
old = p.scene
for bad in [lambda: p.set_appearance({'metalness':2}),
            lambda: setattr(p,'scene',dict(lights=[dict(type='pointless')])),
            lambda: setattr(p,'scene',dict(camera='Gone')),
            lambda: p.render(FOLDER+'bad.png',width=0),
            lambda: p.render(FOLDER+'bad.png',samples=0),
            lambda: p.render(FOLDER+'headless.png',transparent=True)]:
    try:
        bad()
        assert False
    except bl.Error:
        assert p.scene == old
p.save(FOLDER+'render.blpart')
p.close()
q=bl.open(FOLDER+'render.blpart')
assert q.scene == old
assert q.appearance(q.faces(normal='Z')[0])['color'] == '#005577'
a=bl.new_assembly()
a.insert(q)
a.scene = old
assert a.scene == old
)"));
}

TEST_F(Python, Manufacturing) {
    write("scan.xyz", "2 0 0\n3 0 0\n2 1 0\n");
    write("board.gbr", "%FSLAX24Y24*%%MOMM*%X0Y0D02*X100000Y0D01*X100000Y100000D01*X0Y100000D01*X0Y0D01*M02*");
    write("drills.drl", "M48\nMETRIC,TZ\nT1C2\n%\nT1\nX5000Y5000\nM30\n");
    run(QStringLiteral(R"(
import math
p = bl.new_part()
p.box(10,10,10)
assert p.insert_point_cloud(FOLDER+'scan.xyz') == 3
p.align_point_cloud([((2,0,0),(0,0,0)), ((3,0,0),(1,0,0)), ((2,1,0),(0,1,0))])
c = p.compare_point_cloud()
assert len(c['distances']) == 3 and c['max'] < 1e-7 and c['rms'] < 1e-7
assert isinstance(bl.slicers(), list)
for attempt in (lambda: p.send_to_slicer('missing-3mf-handler'),
                lambda: p.align_point_cloud([((1,2,3),(1,2,3))]),
                lambda: p.insert_point_cloud(FOLDER+'gone.xyz')):
    try: attempt()
    except bl.Error: pass
    else: raise AssertionError()
assert c == p.compare_point_cloud()
b = bl.new_part()
sk = b.import_board(FOLDER+'board.gbr', FOLDER+'drills.drl')
b.extrude(sk, 1.6)
assert abs(b.volume - (100-math.pi)*1.6) < 1e-5
)"));
}

TEST_F(Python, AnalysisAndSections) {
    run(QStringLiteral(R"(
import math
p = bl.new_part()
block = p.box(10,10,10)
p.box(10,10,10,at=(15,0),merge=False)
a,b = p.bodies
pair = p.minimum_distance(a,b)
assert abs(pair["distance"]-5) < 1e-6
assert abs(math.dist(pair["first"],pair["second"])-5) < 1e-6
assert p.minimum_distance(block.end_cap,b)["distance"] == 5
assert p.minimum_distance(a.edges()[0],b.edges()[0])["distance"] >= 5
groups = p.draft_analysis(a,block.end_cap,3)
assert len(groups["insufficient"]) == 4 and len(groups["negative"]) == 1
assert p.deviation(a,a)["rms"] == 0
assert abs(p.deviation(a,b)["max"] - 15) < 1e-6
p.save_section("A",on=block.end_cap,offset="-2mm",flip=True,cap=False)
p.save_section("B",on="Top")
p.save(FOLDER + "views.blpart")
q = bl.open(FOLDER + "views.blpart")
assert set(q.section_views()) == {"A","B"}
view = q.show_section("A")
assert view["flip"] and not view["cap"] and view["offset"] == -2
q.delete_section("A")
assert set(q.section_views()) == {"B"}
assert q.show_section() == {}
p = bl.new_part()
c = p.cylinder(20,10)
wall = c.faces(type="cylinder")[0]
assert abs(p.curvature(wall,0,3)["mean"] - 0.05) < 1e-6
assert abs(p.curvature_map(wall, "maximum")["min"] - 0.1) < 1e-6
teeth = p.curvature_comb(c.end_cap.edges()[0],10)
assert len(teeth) == 10 and abs(math.hypot(*teeth[0][1]) - .1) < 1e-6
for bad in (lambda: p.save_section("",on="Front"), lambda: p.show_section("missing"),
            lambda: p.curvature_map(wall,"bad"), lambda: p.draft_analysis(a,"Z",3),
            lambda: p.draft_analysis(p.bodies[0],"Z",90)):
    try:
        bad()
        assert False
    except bl.Error:
        pass
)"));
}

TEST_F(Python, DirectFaceEdits) {
    run(QStringLiteral(R"(
from math import pi
p = bl.new_part()
box = p.box(40,30,10)
push = p.push_pull(box.end_cap,5)
assert abs(p.volume - 18000) < 1e-5
p.set_value("PushPull1.Distance",3)
assert abs(p.volume - 15600) < 1e-5
p.move_faces(box.end_cap, by=(0,0,-2))
assert abs(p.volume - 13200) < 1e-5
p.offset_faces([box.end_cap,box.start_cap],2)
assert abs(p.volume - 18000) < 1e-5
p.replace_face(box.end_cap,p.plane("Front",17))
assert abs(p.volume - 22800) < 1e-5
before = p.volume
for bad in (lambda: p.push_pull(box.end_cap,-100), lambda: p.push_pull(box.end_cap,0),
            lambda: p.move_faces(box.end_cap), lambda: p.set_value("PushPull1.Distance",-50)):
    try:
        bad()
        assert False
    except bl.Error:
        assert abs(p.volume-before) < 1e-5
p.delete_faces(box.end_cap,heal=False)
assert p.bodies[0].is_surface and len(p.faces()) == 5 and p.volume == 0
p = bl.new_part()
cyl = p.cylinder(20,10)
p.push_pull(cyl.end_cap,2)
assert abs(p.volume - pi*100*12) < 1e-5
wall = p.faces(type="cylinder")[0]
p.offset_faces(wall,2)
assert abs(p.volume - pi*144*12) < 1e-5
try:
    p.push_pull(p.faces(type="cylinder")[0],2)
    assert False
except bl.Error:
    pass
p = bl.new_part()
b = p.box(20,20,10)
p.offset_surface(b.end_cap,4)
p.replace_face(b.end_cap,p.bodies[1])
assert abs(p.volume-5600) < 1e-5
)"));
}

TEST_F(Python, FaceEditsAroundBoresAndBosses) {
    run(QStringLiteral(R"(
from math import pi
p = bl.new_part()
b = p.box(40,30,10)
p.cylinder(6,10,cut=True)
p.push_pull(b.end_cap,2)
p.offset_faces(p.faces(type="cylinder")[0],1)
assert abs(p.volume - 12*(1200 - 4*pi)) < 1e-5
p = bl.new_part()
b = p.box(40,30,10)
boss = p.cylinder(8,6,on=b.end_cap)
wall = p.faces(type="cylinder")[0]
p.move_faces([boss.end_cap,wall],by=(2,0,0))
assert abs(p.volume - (12000 + 96*pi)) < 1e-5
assert abs(p.mass_properties()["center"][0] - 2*96*pi/p.volume) < 1e-5
p.equations = {"MoveFaces1.DX": "4mm"}
assert abs(p.mass_properties()["center"][0] - 4*96*pi/p.volume) < 1e-5
p.delete_faces([boss.end_cap,wall])
assert abs(p.volume-12000) < 1e-5
)"));
}

TEST_F(Python, SurfaceTools) {
    run(QStringLiteral(R"(
p = bl.new_part()
box = p.box(20,16,8)
rim = box.end_cap.edges()
p.boundary_surface(rim)
assert abs(p.bodies[-1].area - 320) < 1e-5
p.patch_surface(rim, points=[(0,0,10)])
assert p.bodies[-1].area > 320
p = bl.new_part()
box = p.box(20,16,8)
for face in box.faces():
    p.offset_surface(face)
p.knit_surface(p.bodies[1:], solid=True)
assert len(p.bodies) == 2 and abs(p.bodies[-1].volume - 2560) < 1e-5
p = bl.new_part()
p.box(20,16,8)
s = p.sketch()
s.rectangle((-5,-4),(5,4))
s.circle((0,0),1)
p.planar_surface(s)
p.untrim_surface(p.bodies[-1].faces()[0], holes_only=True)
assert abs(p.bodies[-1].area - 80) < 1e-5
p.trim_surface(p.bodies[-1], "Right", [1])
assert abs(p.bodies[-1].area - 40) < 1e-5
p.untrim_surface(p.bodies[-1].faces()[0])
assert abs(p.bodies[-1].area - 80) < 1e-5
p.extend_surface(p.bodies[-1].edges(parallel_to="Y")[0], 2)
assert abs(p.bodies[-1].area - 96) < 1e-5
p.save(FOLDER + "trim.blpart")
q = bl.open(FOLDER + "trim.blpart")
assert abs(q.bodies[-1].area - 96) < 1e-5
q.set_value("ExtendSurface1.Distance", 3)
assert abs(q.bodies[-1].area - 104) < 1e-5
p = bl.new_part()
p.box(20,16,8)
s = p.sketch()
s.rectangle((-5,-4),(5,4))
p.planar_surface(s)
for bad in (lambda: p.thicken_surface(p.bodies[-1],0),
            lambda: p.trim_surface(p.bodies[-1],"Right",[3]),
            lambda: p.knit_surface(p.bodies)):
    try:
        bad()
        assert False
    except bl.Error:
        assert len(p.bodies) == 2 and p.bodies[-1].is_surface
p.thicken_surface(p.bodies[-1],4,both=True,cut=True)
assert len(p.bodies) == 1 and abs(p.volume - 2400) < 1e-5
)"));
}

TEST_F(Python, SurfaceCuttersAndCurvedExtension) {
    run(QStringLiteral(R"(
from math import pi
for mode in ["sketch","sheet","solid"]:
    p = bl.new_part()
    s = p.sketch()
    s.rectangle((-10,-5),(10,5))
    p.planar_surface(s)
    if mode == "solid":
        p.box(12,15,3,at=(6,0))
        cutter = p.bodies[-1]
    elif mode == "sketch":
        cutter = p.sketch()
        cutter.line((0,-8),(0,8))
    else:
        path = p.sketch(on="Right")
        path.rectangle((-10,-10),(10,10))
        p.planar_surface(path)
        cutter = p.bodies[-1]
    p.trim_surface(p.bodies[0],cutter,remove=True)
    assert abs(p.bodies[0].area - 100) < 1e-5
p = bl.new_part()
c = p.cylinder(20,10)
p.offset_surface(c.faces(type="cylinder")[0])
e = p.bodies[-1].edges(type="circle")[0]
p.extend_surface(e,3)
assert abs(p.bodies[-1].area - 260*pi) < 1e-4
p = bl.new_part()
s = p.sketch()
s.line((0,0),(10,0))
s.line((10,0),(10,10))
p.extruded_surface(s,5)
p.thicken_surface(p.bodies[0],1,both=True)
assert abs(p.volume - 100) < 1e-5, p.volume
)"));
}

TEST_F(Python, SurfaceRailsKnitAndMerge) {
    run(QStringLiteral(R"(
p = bl.new_part()
a = p.sketch()
a.line((-5,0),(5,0))
b = p.sketch()
b.line((-5,8),(5,8))
p.boundary_surface([a,b])
assert abs(p.bodies[0].area - 80) < 1e-5
s = p.sketch()
s.rectangle((-5,8.002),(5,10))
p.planar_surface(s)
try:
    p.knit_surface(p.bodies,tolerance=0.0001)
    assert False
except bl.Error:
    assert len(p.bodies) == 2
p.knit_surface(p.bodies,tolerance=0.01)
assert len(p.bodies) == 1 and p.bodies[0].is_surface
for reverse in [True,False]:
    p = bl.new_part()
    box = p.box(20,16,8)
    p.offset_surface(box.end_cap)
    p.thicken_surface(p.bodies[-1],2,reverse=reverse,merge=True)
    assert len(p.bodies) == 1
    assert abs(p.volume - (2560 if reverse else 3200)) < 1e-5
)"));
}

TEST_F(Python, SurfaceFeatures) {
    run(QStringLiteral(R"(
from math import pi
p = bl.new_part()
s = p.sketch()
s.rectangle((-5,-3),(5,3))
flat = p.planar_surface(s)
assert flat.type == "planar_surface" and len(flat.edges()) == 4
assert p.bodies[0].is_surface and abs(p.bodies[0].area - 60) < 1e-6
p.offset_surface(flat.faces(), 7)
assert p.volume == 0 and abs(p.mass_properties()["area"] - 120) < 1e-5
p.save(FOLDER + "sheets.blpart")
q = bl.open(FOLDER + "sheets.blpart")
assert len(q.bodies) == 2 and all(b.is_surface for b in q.bodies)
try:
    p.export(FOLDER + "sheets.stl")
    assert False
except bl.Error:
    pass
p = bl.new_part()
s = p.sketch()
s.line((5,0),(5,10))
p.extruded_surface(s,5,depth2=2)
p.set_value("ExtrudedSurface1.Depth",8)
assert abs(p.bodies[0].area - 100) < 1e-5
p.revolved_surface(s,"Y")
assert abs(p.bodies[1].area - 100*pi) < 1e-4
path = p.sketch(on="Top")
path.line((5,0),(5,7))
p.swept_surface(s,path)
assert abs(p.bodies[2].area - 70) < 1e-5
b = p.box(30,30,8)
assert not p.bodies[-1].is_surface and abs(p.volume - 7200) < 1e-5
top = p.sketch(on=b.end_cap)
top.line((5,0),(5,10))
p.lofted_surface([s,top])
assert abs(p.bodies[-1].area - 80) < 1e-4
p.ruled_surface(b.end_cap.edges()[0],4,face=b.end_cap)
assert abs(p.bodies[-1].area - 120) < 1e-4
for bad in (lambda: p.planar_surface(s), lambda: p.extruded_surface(s,-1),
            lambda: p.lofted_surface([s]), lambda: p.combine(p.bodies[3],p.bodies[0])):
    try:
        bad()
        assert False
    except bl.Error as e:
        assert str(e)
    assert len(p.bodies) == 6
)"));
}

TEST_F(Python, SketchOnSheetAndCutOnlyMaterial) {
    run(QStringLiteral(R"(
from math import pi
p = bl.new_part()
s = p.sketch()
s.rectangle((-3,-6),(3,6))
p.planar_surface(s)
p.offset_surface(p.bodies[0].faces(),4)
top = p.sketch(on=p.bodies[-1].faces()[0])
top.circle((0,0),1.5)
p.extrude(top,5)
assert [b.is_surface for b in p.bodies] == [True, True, False]
assert abs(p.volume - 11.25*pi) < 1e-6
p.box(8,8,10,cut=True)
assert len(p.bodies) == 2 and p.volume == 0
assert all(b.is_surface and abs(b.area - 72) < 1e-6 for b in p.bodies)
)"));
}

TEST_F(Python, SurfaceRulingsAndOffsetsOnCylinder) {
    run(QStringLiteral(R"(
from math import pi
p = bl.new_part()
c = p.cylinder(20,10)
wall = c.faces(type="cylinder")[0]
for n in (2,-2):
    p.offset_surface(wall,n)
    assert abs(p.bodies[-1].area - (10+n)*20*pi) < 1e-4
for tangent, area in [(True,40*pi),(False,44*pi)]:
    p.ruled_surface(c.end_cap.edges()[0],2,face=wall,tangent=tangent)
    assert abs(p.bodies[-1].area - area) < 1e-3
)"));
}

TEST_F(Python, SheetDevelopment) {
    run(QStringLiteral(R"(
import math
def bracket():
    p=bl.new_part()
    s=p.sketch()
    s.rectangle((0,0),(60,40))
    p.base_flange(s)
    p.edge_flange(p.edge_at((60,20,1)),15)
    return p
p=bracket()
original=p.volume
p.unfold([1])

assert not p.sheet_bends()
p.box(10,5,3,at=(61,20),cut=True)
p.fold()
removed = (10 - 1.42*math.pi/2 + 1.5*math.pi/2)*5
assert abs(original-p.volume-removed)<1e-5 and len(p.sheet_bends())==1
p.unfold()
assert abs(p.volume - ((60+15+1.42*math.pi/2)*40-50))<1e-5
p.fold()
p.flat_pattern(grain=30)
assert abs(original-p.volume-removed)<1e-5
assert len(p.bend_table()) == 1
p.save(FOLDER+'develop.blpart')
q=bl.open(FOLDER+'develop.blpart')
assert abs(q.volume-p.volume)<1e-5 and len(q.bend_table())==1
d=bl.new_drawing()
v=d.view(q,flat_pattern=True,bend_table=True)
d.save(FOLDER+'develop.bldraw')
drawing=bl.open(FOLDER+'develop.bldraw')
drawing.export(FOLDER+'blank.svg')
from pathlib import Path
svg=Path(FOLDER+'blank.svg').read_text(encoding='utf8')
assert "Allowance" in svg and "Grain" in svg and "Up" in svg
p=bracket()
p.edge_flange(p.edge_at((0,20,1)),12,reverse=True)
p.flat_pattern()
rows=p.bend_table()
assert sorted(row["direction"] for row in rows)==["down","up"]
assert all(abs(r["allowance"]-1.42*math.pi/2)<1e-5 for r in rows)
p.export_flat(FOLDER+"bends.dxf")
data=Path(FOLDER+"bends.dxf").read_text().splitlines()
layers=[data[i+1] for i,v in enumerate(data[:-1]) if v.strip()=="8"]
assert layers.count("BEND_UP")==1 and layers.count("BEND_DOWN")==1
assert "GRAIN" in layers and "OUTLINE" in layers
p.unfold([1])
assert len(p.sheet_bends())==1
p.fold()
assert len(p.sheet_bends())==2
p=bl.new_part()
b=p.box(60,40,20)
p.shell(b.end_cap,1)
rips=[e for e in p.edges(parallel_to='Z') if abs(e.length-20)<1e-6]
assert len(rips)==4
p.convert_sheet(p.face_at((0,0,0)),rips)
assert len(p.sheet_bends())==4
p.flat_pattern()
assert len(p.bend_table())==4

# A round opening reaches across both tangencies. Only the area in
# the strip scales by the ratio of the middle to the neutral radius.
p=bracket()
v=p.volume
p.unfold()
x=1.42*math.pi/4
p.cylinder(5,3,at=(60+x,20),cut=True)
p.fold()
strip=2*(x*math.sqrt(2.5**2-x*x)+2.5**2*math.asin(x/2.5))
expected=math.pi*2.5**2 + (1.5/1.42-1)*strip
assert abs(v-p.volume-expected)<1e-4
p.flat_pattern()
)"));
}

TEST_F(Python, SheetMetal) {
    run(QStringLiteral(R"(
import math
def base():
    p = bl.new_part()
    s = p.sketch()
    s.rectangle((0,0),(60,40))
    p.base_flange(s, material="Mild steel")
    assert len(p.sheet_rules()) >= 7
    return p
def edge(p,x,y,z=1):
    return next(e for e in p.edges() if math.dist(e.middle,(x,y,z)) < 1e-6)
p = base()
p.edge_flange(edge(p,60,20),15)
assert len(p.sheet_bends()) == 1
p.set_value("BaseFlange1.Thickness",1.2)
p.set_value("EdgeFlange1.Angle",45)
b = p.sheet_bends()[0]
assert abs(b["angle"]-45)<1e-6 and b["thickness"] == 1.2
p.save(FOLDER+"folded.blpart")
q = bl.open(FOLDER+"folded.blpart")
assert q.sheet_bends()[0]["inner"] == b["inner"]
other = base()
for bad in (lambda: p.set_value("BaseFlange1.Thickness",0),
            lambda: p.set_value("BaseFlange1.KFactor",1.5),
            lambda: p.set_value("EdgeFlange1.Angle",190),
            lambda: p.hem(edge(other,0,20))):
    try:
        bad()
        assert False
    except bl.Error:
        pass
assert p.sheet_bends()[0]["thickness"] == 1.2
p = base()
s = p.sketch()
s.rectangle((59,10),(70,20))
p.tab(s)
p.hem(edge(p,0,20),kind="closed")
assert len(p.sheet_bends()) == 1
for jog in (True,False):
    p = base()
    s = p.sketch()
    s.line((30,0),(30,40))
    if jog:
        p.jog(s,6,fixed_other=True)
    else:
        p.sketched_bend(s,50)
    assert len(p.sheet_bends()) == (2 if jog else 1)
p = base()
s = p.sketch()
s.line((0,0),(0,15))
p.mitre_flange(s,[edge(p,0,20),edge(p,30,0),edge(p,60,20)])
assert len(p.sheet_bends()) == 3
p = base()
p.edge_flange([edge(p,60,20),edge(p,30,40)],15)
p.sheet_corner([edge(p,62,39.75,9.5),edge(p,59.75,42,9.5)],"butt_first",gap=.3)
assert len(p.sheet_bends()) == 2
)"));
}

TEST_F(Python, Weldments) {
    run(QStringLiteral(R"(
from math import pi
p = bl.new_part()
assert "SHS 20x20x2" in p.profiles()
s = p.sketch("Front")
s.line((0,0),(100,0))
s.line((100,0),(100,60))
rails = p.structural_member(s,"SHS 20x20x2",corner="first",gap=1)
a,b = p.bodies
assert abs(a.length-110)<1e-6 and abs(b.length-49)<1e-6
assert a.profile=="SHS 20x20x2" and len(p.cut_list())==2
p.set_value("Member1.Gap",2)
assert abs(b.length-48)<1e-6
p.trim_extend(a,b,gap=1)
assert abs(a.length-89)<1e-6
before=p.volume
p.end_cap(a,3,start=True,inset=1,chamfer=2)
assert abs(p.volume-before-3*(18*18-8))<1e-4
before=p.volume
p.gusset(a,b,20,3)
assert abs(p.volume-before-600)<1e-4
p = bl.new_part()
s = p.sketch("Front")
s.arc((0,0),(100,0),(0,100))
p.structural_member(s,"Flat 30x5")
assert abs(p.volume-150*50*pi)<1e-4
p = bl.new_part()
s = p.sketch("Front")
s.circle((0,0),4)
p.save_profile(s,FOLDER+"round.blprofile")
line = p.sketch("Top")
line.line((0,0),(50,0))
p.structural_member(line,FOLDER+"round.blprofile",at=(2,0),angle=30)
assert abs(p.volume-800*pi)<1e-4
p=bl.new_part()
s=p.sketch("Front")
s.line((0,0),(100,0))
s.line((100,-60),(100,60))
p.structural_member(s,"Flat 30x5",corner="separate")
a,b=p.bodies
p.fillet(a.edges()[0],0.5)
before=p.volume
try:
    p.trim_extend(a,b)
    assert False
except bl.Error:
    assert abs(p.volume-before)<1e-6
)"));
}

TEST_F(Python, WeldSectionOriginAndPlates) {
    run(QStringLiteral(R"(
from math import pi
p = bl.new_part()
s = p.sketch("Front")
s.circle((30,0),4)
p.save_profile(s,FOLDER+"offset.blprofile")
path = p.sketch("Front")
path.line((0,0),(100,0))
path.line((100,0),(100,100))
p.structural_member(path,FOLDER+"offset.blprofile",at=(30,0))
assert abs(p.volume-3200*pi)<1e-4
assert abs(p.bodies[0].length-104)<1e-5
p = bl.new_part()
s = p.sketch("Front")
s.arc((0,0),(100,0),(0,100))
p.structural_member(s,"CHS 40x3")
before = p.volume
p.end_cap(p.bodies[0],2)
assert abs(p.volume-before-800*pi)<1e-4
p = bl.new_part()
s = p.sketch("Front")
s.line((0,0),(100,0))
s.line((0,0),(100,100))
p.structural_member(s,"SHS 20x20x2")
before = p.volume
p.gusset(p.bodies[0],p.bodies[1],30,3,clip=5)
assert abs(p.volume-before-(450-25)*3/2**.5)<1e-4
)"));
}

TEST_F(Python, PlasticParts) {
    run(QStringLiteral(R"(
p = bl.new_part()
b = p.box(50,40,5)
top = b.end_cap
p.box(50,40,15,on=top,merge=False)
mate = p.bodies[1]
joint = p.lip_groove(top,top.edges(),1.5,2,mate=mate,outside=True)
assert joint.type == "lip-groove" and len(p.bodies)==2
p.set_value("LipGroove1.Width",1.75)
h = p.snap_hook(top,(0,0),direction=30,width=5,catch_angle=35)
p.snap_hook_groove(h,mate,clearance=.3)
p.set_value("SnapHook1.Length",10)
p.save(FOLDER+"hooks.blpart")
q=bl.open(FOLDER+"hooks.blpart")
assert all(f.state == "ok" for f in q.features)
p=bl.new_part()
b=p.box(60,40,5)
face=b.end_cap
v=p.volume
p.lip_groove(face,face.edges()[0],2,1,groove_only=True)
assert p.volume < v
p=bl.new_part()
b=p.box(60,40,5)
sk=p.sketch(b.end_cap)
sk.point((-14,0))
sk.point((14,0))
p.mounting_boss(b.end_cap,sketch=sk,size="M3",ribs=4)
p.set_value("MountingBoss1.Ribs",0)
p.mounting_boss(b.end_cap,[(0,0)],size="M4",pin=True,fillet=0)
assert len(p.faces(type="cylinder",radius=1.7)) == 2
assert len(p.faces(type="cylinder",radius=2)) == 1
v=p.volume
for bad in (lambda: p.mounting_boss(b.end_cap,[(0,12)],size="M70"),
            lambda: p.snap_hook(b.end_cap,(50,0)),
            lambda: p.snap_hook(b.end_cap,(0,10),catch_angle=90),
            lambda: p.set_value("MountingBoss1.Diameter",1)):
    try:
        bad()
        assert False
    except bl.Error:
        pass
assert abs(p.volume-v)<1e-6
)"));
}

TEST_F(Python, PlasticRibsAndRims) {
    run(QStringLiteral(R"(
import math
p = bl.new_part()
b = p.cylinder(40,5)
f = b.end_cap
p.lip_groove(f,f.edges(),2,1)
assert abs(p.volume-math.pi*(20**2*5+18**2-16**2)) < 1e-4
p = bl.new_part()
b = p.box(60,40,20)
p.shell(b.end_cap,2)
floor = p.face_at((0,0,2))
boss = p.mounting_boss(floor,[(0,0)],ribs=4,to_walls=True)
assert boss.state == "ok"
# The four radial ribs touch the inner walls, 28 or 18 mm from the centre.
for x,y in ((28,0),(-28,0),(0,18),(0,-18)):
    edge = p.edge_at((x,y,6))
    assert math.dist(edge.middle,(x,y,6)) < 1e-5
p = bl.new_part()
b = p.box(60,40,10)
f = b.end_cap
lip = p.lip_groove(f,f.edges(),2,2)
names = {face.name for face in lip.faces()}
assert len(names) == 9
p.set_value("LipGroove1.Width",2.3)
assert {face.name for face in lip.faces()} == names
)"));
}

TEST_F(Python, CurveAndFillPatterns) {
    run(QStringLiteral(R"(
from math import pi
p = bl.new_part()
p.box(4,2,3,at=(10,0))
path = p.sketch()
path.arc((0,0),(10,0),(-10,0))
f = p.pattern(p.bodies, path=path, count=3, merge=False, turn=True)
assert len(p.bodies) == 3 and abs(p.bodies[1].bounds[0][1] - 8) < 1e-5
p.set_value("CurvePattern1.Count",5)
assert len(p.bodies) == 5
p.save(FOLDER + "curve.blpart")
q = bl.open(FOLDER + "curve.blpart")
assert len(q.bodies) == 5
for bad in (lambda: p.pattern(p.bodies), lambda: p.pattern(p.bodies,path=path,count=1),
            lambda: p.pattern(p.bodies,path="bad"), lambda: p.pattern(p.bodies,path=path,skip=[0]),
            lambda: p.set_value("CurvePattern1.Count",1),
            lambda: p.pattern(p.bodies,path=path,spacing=100,count=3)):
    try:
        bad()
        assert False
    except bl.Error as e:
        assert str(e)
    assert len(p.bodies) == 5

p = bl.new_part()
plate = p.cylinder(50.4,10)
hole = p.cylinder(4,20,cut=True)
p.pattern(hole,fill=plate.end_cap,spacing="10mm",margin=3,layout="rings",skip=[1])
assert abs(p.volume - pi*(25.2**2 - 19*4)*10) < 1e-4
p.equations = {"FillPattern1.Spacing":"15mm"}
assert abs(p.volume - pi*(25.2**2 - 6*4)*10) < 1e-4
p.save(FOLDER + "fill.blpart")
q = bl.open(FOLDER + "fill.blpart")
assert abs(q.volume - p.volume) < 1e-4
try:
    p.set_value("FillPattern1.Margin",50)
    assert False
except bl.Error:
    assert p.values["FillPattern1.Margin"] == 3

p = bl.new_part()
b = p.box(40,30,8)
h = p.hole(face=b.end_cap, positions=[(0,0)], diameter=3)
p.pattern(h,fill=b.end_cap,spacing=8,layout="staggered",margin=1,angle=15)
assert abs(p.volume - (9600 - 15*8*pi*1.5**2)) < 1e-4
)"));
}

TEST_F(Python, ThinExtrudeRevolveAndCuts) {
    run(QStringLiteral(R"(
from math import pi
p = bl.new_part()
s = p.sketch()
s.line((0,0),(20,0))
p.extrude(s,10,thin="2mm",thin_side="first")
assert abs(p.volume - 400) < 1e-5 and abs(p.bounds[0][1] + 2) < 1e-5
p.set_value("Extrude1.Thickness",3)
assert abs(p.volume - 600) < 1e-5
p.equations = {"Extrude1.Thickness": "Extrude1.Depth / 5"}
assert abs(p.volume - 400) < 1e-5

p = bl.new_part()
s = p.sketch()
s.rectangle((10,0),(20,10))
p.revolve(s,"Y",90,thin=2,thin_side="second",cap_ends=True)
p.set_value("Revolve1.Thickness",1)
p.save(FOLDER + "turn.blpart")
q = bl.open(FOLDER + "turn.blpart")
assert abs(q.volume - p.volume) < 1e-5 and q.values["Revolve1.Thickness"] == 1
before = p.volume, p.values, len(p.features)
for bad in (lambda: p.set_value("Revolve1.Thickness",6), lambda: p.extrude(s,10,thin=0),
            lambda: p.revolve(s,"Y",thin=2,thin_side="bad"),
            lambda: setattr(p, "equations", {"Revolve1.Thickness":"7mm"})):
    try:
        bad()
        assert False
    except bl.Error as e:
        assert str(e)
    assert before == (p.volume, p.values, len(p.features)) and not p.equations

p = bl.new_part()
p.box(40,40,10)
s = p.sketch()
s.line((-8,0),(8,0))
p.cut(s,thin=2)
assert abs(p.volume - (16000 - 320)) < 1e-5
p = bl.new_part()
p.box(40,40,20)
s = p.sketch()
s.line((10,0),(10,8))
p.revolve(s,"Y",cut=True,thin=2)
assert abs(p.volume - (32000 - 160*pi)) < 1e-4
)"));
}

TEST_F(Python, SketchOnStretchedFace) {
    run(QStringLiteral(R"(
p = bl.new_part()
p.box(40,30,20)
p.scale(p.bodies, (1.5,1,2))
s = p.sketch(p.face_at((0,0,40)))
s.rectangle((-2,-2),(2,2))
p.extrude(s,5)
assert abs(p.volume - 72080) < 1e-4
)"));
}

TEST_F(Python, SplitBodiesFacesAndScale) {
    run(QStringLiteral(R"(
p = bl.new_part()
p.box(40,30,20)
p.bodies[0].name = "Plate"
cut = p.split_body(p.bodies[0], "Right", keep=[2])
assert cut.type == "split_body" and len(p.bodies) == 1
assert p.bodies[0].name == "Plate-2" and abs(p.volume - 12000) < 1e-5
s = p.sketch()
s.line((8,-20),(8,20))
mark = p.split_faces(p.face_at((10,0,20)), s)
assert mark.type == "split_faces" and len(p.faces()) == 7
assert abs(p.volume - 12000) < 1e-5
resize = p.scale(p.bodies, (2,1,3), about="centre")
assert resize.type == "scale" and abs(p.volume - 72000) < 1e-4
p.set_value("Scale1.FactorX", 1)
p.equations = {"Scale1.FactorZ": "Scale1.FactorX * 2"}
assert abs(p.volume - 24000) < 1e-4
before = p.volume, p.values, len(p.features)
for bad in (lambda: p.scale(p.bodies, 0), lambda: p.scale(p.bodies, (1,2,-1)),
            lambda: p.split_body(p.bodies, "Right"), lambda: p.set_value("Scale1.FactorX", 0)):
    try:
        bad()
        assert False
    except bl.Error as e:
        assert str(e)
    assert before == (p.volume, p.values, len(p.features))

q = bl.new_part()
q.box(20,20,10)
q.scale(q.bodies[0], 2, about=("5mm",0,0))
assert abs(q.bounds[0][0] + 25) < 1e-5
q.split_faces(q.face_at((0,0,20)), "Top")
assert len(q.faces()) == 7
q.split_body(q.bodies, "Right")
assert len(q.bodies) == 2 and abs(q.volume - 32000) < 1e-5
)"));
}

TEST_F(Python, RibWebAndDome) {
    run(QStringLiteral(R"(
p = bl.new_part()
p.box(40,30,5)
s = p.sketch(on="Top")
s.line((-10,-15),(10,-15))
rib = p.rib(s, "2mm", reverse=True, side="first")
assert rib.type == "rib" and abs(p.volume - 6400) < 1e-5
p.set_value("Rib1.Thickness", 3)
p.equations = {"Rib1.Draft": "5deg"}
assert p.volume > 6600
before = p.values, p.volume, len(p.features)
for bad in (lambda: p.set_value("Rib1.Draft", 90), lambda: p.rib(s,0), lambda: p.rib(s,1),
            lambda: p.rib(s,1,side="wrong"), lambda: p.web(s,2,reverse=True)):
    try:
        bad()
        assert False
    except bl.Error as e:
        assert str(e)
    assert before == (p.values, p.volume, len(p.features))

p = bl.new_part()
p.box(40,30,5)
p.box(4,30,15,at=(-12,0))
p.box(4,30,15,at=(12,0))
s = p.sketch(on="Top")
s.line((-10,-15),(10,-15))
web = p.web(s,2,reverse=True)
assert web.type == "web" and abs(p.volume - 8800) < 1e-5
p.set_value("Web1.Thickness", 4)
a = p.cylinder(10,10,at=(40,0))
b = p.cylinder(10,10,at=(60,0))
d = p.dome([a.end_cap,b.end_cap],3)
assert d.type == "dome"
p.set_value("Dome1.Height", -2)
p.save(FOLDER + "caps.blpart")
q = bl.open(FOLDER + "caps.blpart")
assert q.values == p.values and abs(q.volume - p.volume) < 1e-4
for h in [0,-20]:
    try:
        p.set_value("Dome1.Height",h)
        assert False
    except bl.Error as e:
        assert str(e)
    assert p.values["Dome1.Height"] == -2
)"));
}

TEST_F(Python, Primitives) {
    const auto out = run(QStringLiteral(R"(
p = bl.new_part()
box = p.box("4cm", 30, 10, angle=90)
p.cylinder(8, 10, on=box.end_cap, at=(2, 1), reverse=True, cut=True)
p.sphere(6, at=(45, 0), merge=False)
p.cone(16, 20, top_diameter=4, at=(70, 0))
p.torus(20, 5, at=(100, 0))
p.spring(16, 2, 6, 3.5, left_hand=True, at=(130, 0))
s = p.sketch()
s.line((150, 0), (150, 45))
p.pipe(s, 8, wall=1)
p.pipe(box.edges(parallel_to="Z")[0], 3, merge=False)
assert len(p.bodies) == 7
assert p.values["Spring1.Turns"] == 3.5
p.set_value("Box1.Width", 44)
p.set_value("Cylinder1.Diameter", 9)
p.set_value("Sphere1.Diameter", 5)
p.set_value("Cone1.TopDiameter", 0)
p.set_value("Torus1.RingDiameter", 22)
p.set_value("Spring1.Turns", 2.25)
p.set_value("Pipe1.Wall", 2)
p.equations = {"Spring1.Pitch": "Spring1.WireDiameter * 3", "Pipe1.OuterDiameter": "10mm"}
assert p.values["Pipe1.OuterDiameter"] == 10
print([f.type for f in p.features])
p.save(FOLDER + "primitives.blpart")
q = bl.open(FOLDER + "primitives.blpart")
assert q.values == p.values and abs(p.volume - q.volume) < 0.001
)"));
    EXPECT_EQ(out.trimmed(), QStringLiteral("['box', 'cylinder', 'sphere', 'cone', 'torus', 'spring', "
                                            "'sketch', 'pipe', 'pipe']"));
}

TEST_F(Python, RefusesBadPrimitiveSizesWithoutChangingThePart) {
    run(QStringLiteral(R"(
p = bl.new_part()
s = p.sketch()
s.line((0, 0), (0, 20))
p.pipe(s, 10, wall=1)
before = p.values, p.volume, len(p.features)
for bad in (lambda: p.box(1, 0, 1), lambda: p.cylinder(-1, 2), lambda: p.sphere(0),
            lambda: p.cone(6, 3, -1), lambda: p.torus(5, 6), lambda: p.spring(2, 3, 4, 5),
            lambda: p.spring(20, 3, 2, 4), lambda: p.pipe(s, 10, wall=5),
            lambda: p.set_value("Pipe1.Wall", 5), lambda: setattr(p, "equations", {"Pipe1.Wall": "6mm"})):
    try:
        bad()
        assert False
    except bl.Error as e:
        assert str(e)
    assert before == (p.values, p.volume, len(p.features))
assert not p.equations
)"));
}

TEST_F(Python, CopiesPrimitivesWhoseSupportsTheyConsumed) {
    run(QStringLiteral(R"(
p = bl.new_part()
base = p.box(20, 10, 10, at=(20, 0))
boss = p.box(20, 10, 10, on=base.end_cap, at=(20, 0))
p.linear_pattern(boss, "X", 40, 2)
p.mirror("Right", features=boss)
assert len(p.bodies) == 3 and abs(p.volume - 8000) < 1e-6
p.set_value("Box1.Height", 18)
assert abs(p.volume - 9600) < 1e-6

p = bl.new_part()
block = p.box(40, 30, 10)
rod = p.pipe(block.edges(parallel_to="Z")[0], 4)
p.linear_pattern(rod, "X", 60, 2)
assert len(p.bodies) == 2
)"));
}

TEST_F(Python, RefusesEmptyPrimitiveCutsAndInvalidSuppressedSizes) {
    run(QStringLiteral(R"(
p = bl.new_part()
base = p.box(40, 30, 10)
try:
    p.cylinder(5, 8, on=base.end_cap, cut=True)
    assert False
except bl.Error as e:
    assert "removes no material" in str(e)
assert len(p.features) == 1 and abs(p.volume - 12000) < 1e-6
p.cylinder(5, 8, on=base.end_cap, at=(16, 0), cut=True, reverse=True)
spring = p.spring(20, 2, 4, 4, at=(60, 0))
spring.suppressed = True
before = p.values, p.volume
for bad in (lambda: p.set_value("Box1.Width", 15),
            lambda: p.set_value("Spring1.WireDiameter", 30),
            lambda: setattr(p, "equations", {"Spring1.Pitch": "1mm"})):
    try:
        bad()
        assert False
    except bl.Error as e:
        assert str(e)
    assert before == (p.values, p.volume) and not p.equations
)"));
}

TEST_F(Python, MakesAPartSavesAndDrawsIt) {
    const QString out = run(QString::fromLatin1(kPlate) + QStringLiteral(R"(
print([f.name for f in part.features])
print(len(part.faces(type="cylinder", radius=3.3)), round(part.volume, 3))
try:
    part.material = "steel"
except bl.Error as e:
    assert "Plain carbon steel" in str(e)
part.material = "plain carbon steel"
part.properties = {"Description": "Grundplatte ö"}
part.save(FOLDER + "plate.blpart")
drawing = bl.auto_drawing(part, standard="ISO", sheet="A3")
print(drawing.missing_dimensions, len(drawing.export(FOLDER + "plate.pdf")))
drawing.save(FOLDER + "plate")
part.export(FOLDER + "plate.step")
part.export(FOLDER + "plate.stl", quality="coarse")
)"));
    EXPECT_EQ(out.split(QLatin1Char('\n')).value(0), QStringLiteral("['Sketch1', 'Extrude1', 'Fillet1', 'Sketch2', 'Hole1']"));
    const double volume = 100 * 60 * 20 - (4 - M_PI) * 25 * 20 - 4 * M_PI * (3.3 * 3.3 * 13.6 + 5.5 * 5.5 * 6.4);
    EXPECT_EQ(out.split(QLatin1Char('\n')).value(1), QStringLiteral("4 %1").arg(QString::number(volume, 'f', 3)));
    EXPECT_EQ(out.split(QLatin1Char('\n')).value(2), QStringLiteral("[] 1"));
    const doc::LoadedPart part = doc::loadPart(folder.filePath(QStringLiteral("plate.blpart")));
    ASSERT_TRUE(part.ok) << part.error.toStdString();
    EXPECT_EQ(part.model.properties.front().value, QStringLiteral("Grundplatte ö"));
    EXPECT_TRUE(part.model.material.isSet());
    EXPECT_TRUE(drawing::loadDrawing(folder.filePath(QStringLiteral("plate.bldraw"))).ok);
    for (const char* name : {"plate.pdf", "plate.step", "plate.stl"}) {
        EXPECT_GT(QFileInfo(folder.filePath(QLatin1String(name))).size(), 1000) << name;
    }
}

// Meshes come back as bodies; a DXF file is a part with the drawing in Sketch1, ready to extrude.
TEST_F(Python, OpensMeshesAndDxfFiles) {
    write(QStringLiteral("plate.dxf"), "0\nSECTION\n2\nENTITIES\n0\nLWPOLYLINE\n90\n4\n70\n1\n10\n0\n20\n0\n10\n40\n20\n0\n"
                                       "10\n40\n20\n20\n10\n0\n20\n20\n0\nENDSEC\n0\nEOF\n");
    const QString out = run(QStringLiteral(R"(
p = bl.new_part()
sk = p.sketch()
sk.rectangle_center((0, 0), 40, 20)
p.extrude(sk, 10)
for name in ("block.3mf", "block.stl", "block.obj"):
    p.export(FOLDER + name)
    m = bl.open(FOLDER + name)
    print(name, len(m.bodies), round(m.bodies[0].volume))
d = bl.open(FOLDER + "plate.dxf")
d.extrude(d.sketches[0], 5)
print([f.name for f in d.features], round(d.volume))
try:
    d.save()
except bl.Error as e:
    print("not over the DXF file")
)"));
    EXPECT_EQ(out, QStringLiteral("block.3mf 1 8000\nblock.stl 1 8000\nblock.obj 1 8000\n['Sketch1', 'Extrude1'] 4000\n"
                                  "not over the DXF file\n"));
}

TEST_F(Python, AFeatureThatFailsChangesNothing) {
    const QString out = run(QString::fromLatin1(kPlate) + QStringLiteral(R"(
before = part.volume, len(part.features), len(part.sketches)
for attempt in (lambda: part.fillet(part.edges(parallel_to="Z"), radius=500),
                lambda: part.hole(face=part.faces(normal="-Z")[0], positions=[(900, 0)], diameter=5),
                lambda: part.extrude(part.sketches[0], depth=0),
                lambda: part.sketch(on="Nowhere"),
                lambda: part.set_value("Nothing.Depth", 3)):
    try:
        attempt()
    except bl.Error as e:
        print("refused:", e)
print((part.volume, len(part.features), len(part.sketches)) == before)
part.undo()
print(len(part.features))
)"));
    EXPECT_EQ(out.count(QStringLiteral("refused:")), 5) << out.toStdString();
    EXPECT_TRUE(out.contains(QStringLiteral("True\n"))) << out.toStdString();
}

TEST_F(Python, ValuesEquationsAndUnits) {
    const QString out = run(QStringLiteral(R"(
part = bl.new_part(units="in")
sk = part.sketch()
rect = sk.rectangle_center((0, 0), width=2, height="1in")
width = sk.dimension(rect.width, 40)
part.extrude(sk, depth="0.5in", name="Block")
print(part.units, part.bounds[1])
part.set_value("Block.Depth", 10)
print(part.bounds[1], part.values["Block.Depth"])
part.equations = {"Height": "30mm", "Block.Depth": "Height / 2"}
print(part.bounds[1][2])
width.value = 60
print(part.bounds[1][0])
try:
    part.equations = {"Block.Depth": "Nothing * 2"}
except bl.Error as e:
    print("refused:", e)
)"));
    const QStringList lines = out.split(QLatin1Char('\n'));
    EXPECT_EQ(lines.value(0), QStringLiteral("in (20.0, 12.7, 12.7)")) << out.toStdString();
    EXPECT_EQ(lines.value(1), QStringLiteral("(20.0, 12.7, 10.0) 10.0"));
    EXPECT_EQ(lines.value(2), QStringLiteral("15.0"));
    EXPECT_EQ(lines.value(3), QStringLiteral("30.0"));
    EXPECT_TRUE(lines.value(4).startsWith(QStringLiteral("refused:")));
}

TEST_F(Python, SketchesFromPointToPoint) {
    const QString out = run(QStringLiteral(R"(
part = bl.new_part()
sk = part.sketch("Top")
a = sk.line(sk.origin, (40, 0))
b = sk.line(a.end, (40, 25))
c = sk.line(b.end, a.start)
sk.horizontal(a)
sk.vertical(b)
sk.dimension(a, 40)
height = sk.dimension(b, "1in")
height.value = 30
print(sk.status, part.extrude(sk, 10) and round(part.volume, 6))
for wrong in (a, (1, 2, 3), "40", 7):
    try:
        sk.line((0, 0), wrong)
    except bl.Error as e:
        print("refused:", e)
other = part.sketch("Front")
try:
    other.circle(a.end, 4)
except bl.Error as e:
    print("refused:", e)
# Relations over the wrong entities would hold nothing.
for relation in (lambda: sk.equal(), lambda: sk.parallel(a.start, b.end), lambda: sk.concentric(a, b)):
    try:
        relation()
    except bl.Error as e:
        print("refused:", e)
hole = sk.circle(center=c.start, radius=2)
height.value = 20
print(tuple(round(v, 6) for v in hole.center.xy))
)"));
    EXPECT_TRUE(out.startsWith(QStringLiteral("fully defined 6000.0\n"))) << out.toStdString();
    EXPECT_EQ(out.count(QStringLiteral("refused:")), 8) << out.toStdString();
    EXPECT_TRUE(out.endsWith(QStringLiteral("(40.0, 20.0)\n"))) << out.toStdString();
}

TEST_F(Python, SketchesSplines) {
    const QString out = run(QStringLiteral(R"(
part = bl.new_part()
sk = part.sketch("Front")
base = sk.line((10, 0), (0, 0))
arch = sk.spline([base.end, (0, 10), (10, 10), base.start], through=False)
print(arch.type, len(arch.points), round(part.extrude(sk, 2) and part.volume, 6))
wave = sk.spline([(20, 0), (25, 3), (30, 0)], end_tangent=(1, 0))
h = wave.handle("end")
print(round(h.xy[1], 6), wave.handle("end") == h)
loop = sk.spline([(40, 0), (50, 0), (50, 10), (40, 10)], closed=True)
print(loop.type, round(loop.length, 1) > 30)
for wrong in (lambda: sk.spline([(0, 0)]), lambda: sk.spline([(0, 0), (1, 1)], degree=4),
              lambda: sk.spline([(0, 0), (1, 1)], through=False, end_tangent=(1, 0)),
              lambda: loop.start, lambda: arch.radius, lambda: sk.dimension(arch, 5), lambda: arch.handle()):
    try:
        wrong()
    except bl.Error as e:
        print("refused:", e)
)"));
    EXPECT_TRUE(out.startsWith(QStringLiteral("spline 4 120.0\n0.0 True\nspline True\n"))) << out.toStdString();
    EXPECT_EQ(out.count(QStringLiteral("refused:")), 7) << out.toStdString();
}

TEST_F(Python, SketchesEllipsesAndConics) {
    const QString out = run(QStringLiteral(R"(
part = bl.new_part()
sk = part.sketch("Front")
e = sk.ellipse((0, 0), (6, 0), 4)
print(e.type, len(e.points), round(part.extrude(sk, 2) and part.volume, 4))
other = bl.new_part()
s2 = other.sketch("Front")
base = s2.line((10, 0), (0, 0))
k = s2.conic(base.end, (5, 10), base.start)
print(k.type, k.rho, round(other.extrude(s2, 3) and other.volume, 4))
k.rho = 0.3
half = s2.ellipse((30, 0), (35, 0), 3, start=(35, 0), end=(25, 0))
print(k.rho, len(half.points), round(half.length, 1))
for wrong in (lambda: s2.conic((0, 0), (5, 0), (10, 0)), lambda: setattr(k, "rho", 1.2), lambda: e.radius,
              lambda: sk.dimension(e, 5), lambda: sk.ellipse((0, 0), (6, 0), 4, start=(1, 1)),
              lambda: sk.ellipse((0, 0), (6, 0), 0)):
    try:
        wrong()
    except bl.Error as x:
        print("refused:", x)
)"));
    EXPECT_TRUE(out.startsWith(QStringLiteral("ellipse 3 150.7964\nconic 0.5 100.0\n0.3 5 12.8\n"))) << out.toStdString();
    EXPECT_EQ(out.count(QStringLiteral("refused:")), 6) << out.toStdString();
    EXPECT_TRUE(out.contains(QStringLiteral("An ellipse has no radius."))) << out.toStdString();
}

TEST_F(Python, SketchesText) {
    const QString out = run(QStringLiteral(R"(
part = bl.new_part()
sk = part.sketch("Top")
t = sk.text("HI", at=(0, 0), height=10, align="centre")
print(t.name, t.words, len(t.curves), t.align, t.anchor is not None, t.along)
part.extrude(sk, 2)
v = part.volume
t.words = "HIH"
print(len(t.curves), part.volume > v, t.font != "")
sk.dimension(sk.origin, t.anchor, 20, direction="horizontal")
print(round(t.anchor.xy[0], 6), round(sum(p.xy[0] for c in t.curves for p in c.points) / sum(len(c.points) for c in t.curves)))
line = sk.line((0, -50), (100, -50), construction=True)
on = sk.text("H", along=line, align="centre")
print(on.anchor, on.along.name, len(sk.texts))
on.curves[0].delete()
print(len(sk.texts))
for wrong in (lambda: sk.text("x"), lambda: sk.text("  ", at=(0, 0)), lambda: sk.text("x", along=sk.origin),
              lambda: setattr(t, "align", "middle"), lambda: setattr(t, "height", 0)):
    try:
        wrong()
    except (bl.Error, TypeError) as x:
        print("refused:", x)
)"));
    EXPECT_TRUE(out.startsWith(QStringLiteral("Text1 HI 2 centre True None\n3 True True\n20.0 20\nNone Line1 2\n1\n")))
        << out.toStdString();
    EXPECT_EQ(out.count(QStringLiteral("refused:")), 5) << out.toStdString();
}

TEST_F(Python, SketchPatterns) {
    const QString out = run(QStringLiteral(R"(
part = bl.new_part()
sk = part.sketch("Top")
c = sk.circle((10, 0), radius=2)
d = sk.dimension(c, 4)
row = sk.linear_pattern(c, 10, count=4, count2=2, spacing2=6)
print(row.name, row.kind, len(row.copies), round(row.copies[-1][0].center.xy[0], 6), round(row.copies[-1][0].center.xy[1], 6))
d.value = 3
print(round(row.copies[0][0].radius, 6), row.direction, row.direction2)
row.count = 2
row.spacing = 5
print(len(row.copies), round(row.copies[0][0].center.xy[0], 6))
row.copies[0][0].delete()
print(row.skipped, len(row.copies))
row.restore()
print(len(row.copies))
spoke = sk.line((20, 0), (25, 0))
wheel = sk.circular_pattern([spoke], count=4)
print(wheel.name, wheel.center.name, round(wheel.copies[0][0].end.xy[1], 6), round(wheel.angle))
wheel.angle = -180
wheel.count = 3
print(round(wheel.copies[-1][0].end.xy[0], 6), len(sk.patterns))
part.extrude(sk, 1)
print(part.volume > 0)
wheel.delete()
print(len(sk.patterns), spoke.type)
for wrong in (lambda: sk.linear_pattern([], 5), lambda: sk.linear_pattern(c, 0), lambda: sk.linear_pattern(c, 5, count=1),
              lambda: sk.circular_pattern(c, count=1), lambda: sk.circular_pattern(c, angle=0),
              lambda: sk.linear_pattern(sk.origin, 5), lambda: sk.linear_pattern(c, 5, direction=sk.origin)):
    try:
        wrong()
    except (bl.Error, TypeError) as x:
        print("refused:", x)
)"));
    EXPECT_TRUE(out.startsWith(QStringLiteral("LinearPattern1 linear 7 40.0 6.0\n1.5 0.0 90.0\n3 15.0\n[(1, 0)] 2\n3\n"
                                              "CircularPattern1 Origin 25.0 360\n-25.0 2\nTrue\n1 line\n")))
        << out.toStdString();
    EXPECT_EQ(out.count(QStringLiteral("refused:")), 7) << out.toStdString();
}

TEST_F(Python, SketchFoundRelationsAndCurvature) {
    const QString out = run(QStringLiteral(R"(
part = bl.new_part()
sk = part.sketch("Top")
for a, b in (((0, 0), (20, 0)), ((20, 0), (20, 10)), ((20, 10), (0, 10)), ((0, 10.004), (0, 0))):
    sk.line(a, b)
print(sk.add_found_relations(), sk.add_found_relations(within=0.01), sk.add_found_relations())
arc = sk.arc((50, 0), (60, 0), (50, 10))
sp = sk.spline([(50.5, 10.5), (45, 12), (40, 18), (38, 25)], through=False)
sk.curvature(arc, sp)
print(sk.status)
for wrong in (lambda: sk.curvature(sk.curves[0], sk.curves[1]), lambda: sk.add_found_relations(within=-1)):
    try:
        wrong()
    except bl.Error as x:
        print("refused:", x)
)"));
    // Exactly: three corners, the origin, two level and two upright lines; within 0.01 mm the last
    // corner too.
    EXPECT_TRUE(out.startsWith(QStringLiteral("8 1 0\nunder defined\n"))) << out.toStdString();
    EXPECT_EQ(out.count(QStringLiteral("refused:")), 2) << out.toStdString();
}

TEST_F(Python, CurvesInSpace) {
    run(QStringLiteral(R"(
import math
p = bl.new_part()
base = p.sketch("Top")
base.circle((0, 0), 10)
h = p.helix(base, pitch=5, turns=4)
assert h.type == "helix" and h.name == "Helix1"
rod = p.pipe(h, 2)
length = 4 * math.hypot(2 * math.pi * 10, 5)
assert abs(p.volume - math.pi * length) < 1e-3, p.volume
p.set_value("Helix1.Turns", 6)
assert abs(p.volume - math.pi * 1.5 * length) < 1e-3, p.volume
p.undo()
assert abs(p.volume - math.pi * length) < 1e-3
for bad in (lambda: p.pipe(h, 6), lambda: p.helix(base, pitch=5), lambda: p.helix(base, pitch=5, turns=2, height=9),
            lambda: p.set_value("Helix1.Pitch", 0), lambda: p.helix(base, pitch=1, height=10, taper=-60)):
    try:
        bad()
        assert False
    except bl.Error as e:
        assert str(e)
assert len(p.features) == 3 and p.values["Helix1.Pitch"] == 5

# By height and turns, below the sketch and left-handed: a sweep of a round profile along it.
h2 = p.helix(base, height=12, turns=3, reverse=True, clockwise=True)
assert abs(p.values["Helix2.Height"] - 12) < 1e-12 and "Helix2.Pitch" not in p.values
prof = p.sketch("Front")
prof.circle((10, 0), 1)
p.sweep(prof, h2, merge=False)
assert len(p.bodies) == 2 and min(b.volume for b in p.bodies) < math.pi * 3 * math.hypot(2 * math.pi * 10, 4)

# A flat spiral, a pipe along it.
s2 = p.sketch("Top")
s2.circle((60, 0), 3)
sp = p.spiral(s2, 4, 2)
p.pipe(sp, 1.5, merge=False)
assert sp.type == "spiral" and len(p.bodies) == 3

# A line projected onto a round face, and where a plane cuts a box.
q = bl.new_part()
rod = q.cylinder(20, 40, on="Front")
line = q.sketch("Top")
line.line((3, -100), (3, 100))
pc = q.project_curve(line, q.faces(type="cylinder"))
assert pc.type == "projected curve" and pc.state == "ok"
box = q.box(30, 30, 30, at=(100, 0))
cut = q.intersection_curve(box.faces(), "Top")
assert cut.type == "intersection curve" and cut.state == "ok"
for bad in (lambda: q.project_curve(line, box.faces(normal="+X")), lambda: q.intersection_curve(rod.faces(), box.faces())):
    try:
        bad()
        assert False
    except bl.Error as e:
        assert str(e)
p.save(FOLDER + "curves.blpart")
back = bl.open(FOLDER + "curves.blpart")
assert back.values == p.values and abs(back.volume - p.volume) < 1e-6
assert [f.type for f in back.features if "helix" in f.type or "spiral" in f.type] == ["helix", "helix", "spiral"]
print("done")
)"));
}

TEST_F(Python, ModelledThreads) {
    run(QStringLiteral(R"(
p = bl.new_part()
rod = p.cylinder(6, 20)
plain = p.volume
side = rod.faces(type="cylinder")[0]
t = p.thread(side, length=10)
assert t.type == "thread" and t.name == "Thread1" and t.state == "ok", t.message
cut = plain - p.volume
assert 45 < cut < 60, cut
p.set_value("Thread1.Length", 5)
assert abs((plain - p.volume) - cut / 2) < 3, p.volume
p.undo()
assert abs(plain - p.volume - cut) < 1e-6
for bad in (lambda: p.thread(side, "M7x3"), lambda: p.thread(rod.end_cap), lambda: p.thread(side, length=30),
            lambda: p.thread(side, "M6x1", diameter=6, pitch=1), lambda: p.thread(side, clearance=1)):
    try:
        bad()
        assert False
    except bl.Error as e:
        assert str(e)
assert len(p.features) == 2

# An internal thread in a tapped hole, a custom one, a pipe thread, left-handed, from the far end.
nut = p.box(14, 14, 8, at=(30, 0))
p.hole(face=nut.end_cap, kind="tapped", size="M6", positions=[(30, 0)])
bore = [f for f in p.faces(type="cylinder") if abs(f.radius - 2.5) < 1e-6][0]
before = p.volume
inner = p.thread(bore, left_hand=True, flip=True)
assert inner.state == "ok" and 0 < before - p.volume < 30, before - p.volume
q = bl.new_part()
pipe = q.cylinder(13.157, 15)
q.thread(pipe.faces(type="cylinder")[0], "G1/4", offset=2)
q.thread(q.cylinder(10, 10, at=(40, 0)).faces(type="cylinder")[0], diameter=10, pitch=2, clearance=0.2)
assert all(f.state == "ok" for f in q.features), [f.message for f in q.features]
assert "Thread2.Diameter" in q.values and "Thread1.Diameter" not in q.values
p.save(FOLDER + "threads.blpart")
back = bl.open(FOLDER + "threads.blpart")
assert back.values == p.values and abs(back.volume - p.volume) < 1e-6
)"));
}

TEST_F(Python, EmbossAndEngrave) {
    run(QStringLiteral(R"(
p = bl.new_part()
rod = p.cylinder(20, 30)
plain = p.volume
side = rod.faces(type="cylinder")[0]
s = p.sketch("Top")
s.rectangle((-4, -12), (4, -8))
s.text("BL", at=(0, -22), height=6, align="centre")
e = p.emboss(s, side, 1)
assert e.type == "emboss" and e.name == "Emboss1" and e.state == "ok", e.message
raised = p.volume - plain
assert raised > 32 * 1.05, raised
# Wrapped round the side that faces the sketch (+Y), standing 1 mm proud.
lo, hi = p.bodies[0].bounds
assert abs(hi[1] - 11) < 1e-3 and abs(lo[1] + 10) < 1e-3, (lo, hi)
p.set_value("Emboss1.Height", 2)
assert 2 * raised < p.volume - plain < 2.2 * raised, p.volume - plain
p.undo()
assert abs(p.volume - plain - raised) < 1e-6
s2 = p.sketch("Front")
s2.circle((0, 0), 3)
g = p.engrave(s2, rod.end_cap, 0.5)
assert g.name == "Engrave1" and g.state == "ok", g.message
assert abs(plain + raised - p.volume - 3.14159265 * 9 * 0.5) < 1e-3, p.volume
assert "Emboss1.Height" in p.values and "Engrave1.Depth" in p.values
off = p.sketch("Front")
off.rectangle((30, 30), (35, 35))
wide = p.sketch("Top")
wide.rectangle((-40, -12), (40, -8))
for bad in (lambda: p.emboss(off, rod.end_cap, 1), lambda: p.emboss(wide, side, 1), lambda: p.emboss(s, side, 0),
            lambda: p.engrave(s, rod.end_cap, 1)):
    try:
        bad()
        assert False
    except bl.Error as e:
        assert str(e)
assert len([f for f in p.features if f.type == "emboss"]) == 2
p.save(FOLDER + "emboss.blpart")
back = bl.open(FOLDER + "emboss.blpart")
assert back.values == p.values and abs(back.volume - p.volume) < 1e-6
)"));
}

// Opening a file that is open already gives the open document; read again when the file was changed
// since by someone else, refused when the document has unsaved changes as well.
TEST_F(Python, OpenReadsAChangedFileAgain) {
    run(QStringLiteral(R"(
import os, shutil, time
small = bl.new_part()
small.box(10, 10, 10)
small.save(FOLDER + "changing.blpart")
big = bl.new_part()
big.box(20, 10, 10)
big.save(FOLDER + "bigger.blpart")
big.close()
assert bl.open(FOLDER + "changing.blpart") == small and abs(small.volume - 1000) < 1e-6

def rewrite(source):  # another program writes the file
    shutil.copyfile(FOLDER + source, FOLDER + "changing.blpart")
    later = time.time() + 10
    os.utime(FOLDER + "changing.blpart", (later, later))

rewrite("bigger.blpart")
again = bl.open(FOLDER + "changing.blpart")
assert again == small and abs(small.volume - 2000) < 1e-6, small.volume
assert not small.modified
small.undo()  # what it had before is still there
assert abs(small.volume - 1000) < 1e-6
small.redo()

small.box(5, 5, 5)
features = len(small.features)
rewrite("bigger.blpart")
try:
    bl.open(FOLDER + "changing.blpart")
    raise AssertionError("opened over unsaved changes")
except bl.Error as e:
    assert "not saved" in str(e), str(e)
assert small.modified and len(small.features) == features
)"));
}

// A screw in a tapped hole shares the volume of its thread with the hole: a threaded fit, left out of
// the interferences unless asked for. A screw too large for its hole still interferes.
TEST_F(Python, ThreadedFitsAreNotInterferences) {
    run(QStringLiteral(R"(
def screwed(tap):
    plate = bl.new_part(); plate.box(80, 80, 12, on="Top")
    plate.hole(face=plate.face_at((0, 12, 0)), positions=[(20, 20)], kind="tapped", size=tap, depth=10)
    plate.save(FOLDER + tap + "plate.blpart")
    cover = bl.new_part(); cover.box(80, 80, 6, on="Top")
    cover.hole(face=cover.face_at((0, 6, 0)), positions=[(20, 20)], diameter=5.5)
    cover.save(FOLDER + "cover.blpart")
    a = bl.new_assembly(); a.save(FOLDER + tap + "screw.blasm")
    P = a.insert(FOLDER + tap + "plate.blpart"); C = a.insert(FOLDER + "cover.blpart", at=(0, 12, 0))
    a.mate("coincident", C.face_at((0, 0, 30)), P.face_at((0, 12, 30)))
    a.mate("coincident", C.plane("Right"), P.plane("Right"))
    a.mate("coincident", C.plane("Front"), P.plane("Front"))
    screw = a.insert_standard("socket head", "M5", hole=C.faces(type="cylinder")[0], length=16, near=(0, 60, 0))
    return a, P, screw

a, P, screw = screwed("M5")
assert a.interferences() == [], a.interferences()
both = a.interferences(threaded=True)
assert len(both) == 1 and {both[0][0].name, both[0][1].name} == {P.name, screw.name}, both
assert 20 < both[0][2] < 100, both[0][2]

# An M5 screw in an M4 tapped hole cuts beyond the thread: that is an interference.
a, P, screw = screwed("M4")
found = a.interferences()
assert len(found) == 1 and {found[0][0].name, found[0][1].name} == {P.name, screw.name}, found
)"));
}

// A pattern copies a fillet or chamfer with what it rounds: onto the copies' edges.
TEST_F(Python, PatternsCopyFilletsAndChamfers) {
    run(QStringLiteral(R"(
import math
p = bl.new_part()
pad = p.box(30, 30, 10, on=p.plane("Top", 50))
fil = p.fillet(pad.edges(parallel_to="Y"), 4)
one = p.volume
assert abs(one - (9000 - 4 * (16 - math.pi * 4) * 10)) < 1e-3, one
row = p.circular_pattern([fil, pad], p.axis("Top", "Right"), 5)  # given in any order
assert row.state == "ok", row.message
assert abs(p.volume - 5 * one) < 1e-3, (p.volume, 5 * one)
assert len(p.faces(type="cylinder")) == 20, len(p.faces(type="cylinder"))

# Chamfered with two distances: each copy leans the same way.
q = bl.new_part()
plate = q.box(200, 40, 5)
boss = q.box(20, 20, 10, on=plate.faces(normal="+Z")[0])
top = boss.faces(normal="+Z")[0]
ch = q.chamfer(top.edges(), 2, distance2=4)
before = q.volume
lin = q.linear_pattern([boss, ch], q.axis("Front", "Top"), 40, 3)
assert lin.state == "ok", lin.message
assert abs(q.volume - (before + 2 * (before - 200 * 40 * 5))) < 1e-3, (q.volume, before)
assert len(q.faces(type="plane")) == 6 + 3 * (5 + 4), len(q.faces(type="plane"))
)"));
}

TEST_F(Python, SetbackCorners) {
    run(QStringLiteral(R"(
p = bl.new_part()
b = p.box(30, 20, 10)
f = p.fillet(b, 2, setback=4)
assert f.state == "ok", f.message
# Eight corners, each one smooth patch instead of a ball; the twelve rounds stay cylinders.
assert len(f.faces(type="sphere")) == 0 and len(f.faces(type="freeform")) == 8, [x.type for x in f.faces()]
assert len(f.faces(type="cylinder")) == 12
plain = bl.new_part()
plain.fillet(plain.box(30, 20, 10), 2)
assert abs(p.volume - plain.volume) < 0.01 * plain.volume, (p.volume, plain.volume)
assert "Fillet1.Setback" in p.values
p.set_value("Fillet1.Setback", 1)  # inside the rounded corner: refused, with the reason
assert f.state == "error" and "larger" in f.message, (f.state, f.message)
p.undo()
assert f.state == "ok", f.message
p.save(FOLDER + "setback.blpart")
again = bl.open(FOLDER + "setback.blpart")
assert abs(again.volume - p.volume) < 1e-6 and "Fillet1.Setback" in again.values

# A pocket: inside corners at its floor, saddles where its rim meets a wall.
q = bl.new_part()
q.box(60, 40, 20)
pocket = q.box(30, 20, 8, on=q.faces(normal="+Z")[0], cut=True, reverse=True)
r = q.fillet(pocket, 2, setback=4)
assert r.state == "ok", r.message
assert len(r.faces(type="freeform")) == 8 and len(r.faces(type="sphere")) == 0, [x.type for x in r.faces()]
)"));
}

TEST_F(Python, VariableAndFaceFillets) {
    run(QStringLiteral(R"(
import math
spandrel = 1 - math.pi / 4  # the corner a radius-1 round takes off, per mm along it
p = bl.new_part()
b = p.box(20, 20, 10)
plain = p.volume
top_edge = [e for e in b.edges(type="line", parallel_to="X") if e.middle[2] > 9 and e.middle[1] > 9][0]
v = p.fillet(top_edge, 1, end_radius=3)
assert v.state == "ok", v.message
# The radius runs evenly from 1 to 3 along 20 mm: the corner taken off is about the mean of r squared
# (the ball that rolls along it grows, so the round leans a little: 2% more).
assert abs((plain - p.volume) / (spandrel * 20 * (1 + 3 + 9) / 3) - 1.02) < 0.01, plain - p.volume
assert "Fillet1.EndRadius" in p.values
p.set_value("Fillet1.EndRadius", 1)
assert abs(plain - p.volume - spandrel * 20) < 1e-4, plain - p.volume
p.undo()

# The top meets the four sides: rounding where it meets two of them takes those two edges only.
q = bl.new_part()
c = q.box(20, 20, 10)
top = q.faces(normal="Z")[0]
sides = [q.faces(normal="X")[0], q.faces(normal="Y")[0]]
ff = q.face_fillet(top, sides, 2)
assert ff.state == "ok", ff.message
r = bl.new_part()
r.box(20, 20, 10)
r.fillet([e for e in r.edges(type="line") if e.middle[2] > 9 and (e.middle[0] > 9 or e.middle[1] > 9)], 2)
assert abs(r.volume - q.volume) < 1e-6 and 0 < 4000 - q.volume < 2 * 4 * spandrel * 20, (q.volume, r.volume)
bottom = q.faces(normal="-Z")[0]
for bad in (lambda: q.face_fillet(top, [], 1), lambda: q.face_fillet(top, bottom, 1)):
    try:
        bad()
        assert False
    except bl.Error as e:
        assert str(e)
q.save(FOLDER + "fillets.blpart")
back = bl.open(FOLDER + "fillets.blpart")
assert abs(back.volume - q.volume) < 1e-6
p.save(FOLDER + "variable.blpart")
assert bl.open(FOLDER + "variable.blpart").values == p.values
)"));
}

TEST_F(Python, PlateJointsAndDogbones) {
    run(QStringLiteral(R"(
p = bl.new_part()
p.box(100, 60, 6, merge=False)
p.box(100, 6, 40, at=(0, -27), merge=False)  # standing on the floor's back edge
floor, wall = p.bodies
bar = 100 * 6 * 6
j = p.joint(floor, wall)
assert j.state == "ok", j.message
floor, wall = p.bodies
assert abs(floor.volume - (36000 - 0.4 * bar)) < 1e-6 and abs(wall.volume - (24000 - 0.6 * bar)) < 1e-6
assert p.values["Joint1.Fingers"] == 5
p.set_value("Joint1.Fingers", 3)
assert abs(p.bodies[0].volume - (36000 - bar / 3)) < 1e-6
p.undo()
p.set_value("Joint1.Clearance", 0.5)  # each of the 4 meetings of fingers leaves 0.25 mm
assert abs(sum(b.volume for b in p.bodies) - (60000 - bar - 4 * 0.25 * 36)) < 1e-6

# Milled instead: the floor's inside corners between the wall's fingers relieved for a 6 mm tool.
import math
top = [f for f in p.faces(normal="Z") if f.center[2] > 5.9 and f.area > 1000][0]
before = p.bodies[0].volume
d = p.dogbones(top, 6)
assert d.state == "ok", d.message
# Two slots, two corners each, the floor 6 mm thick: two circle segments of 9 (pi / 2 - 1) mm2 a corner.
assert abs(before - p.bodies[0].volume - 4 * 9 * (math.pi / 2 - 1) * 6) < 1e-6, before - p.bodies[0].volume
assert p.values["Dogbone1.ToolDiameter"] == 6
for bad in (lambda: p.joint(p.bodies[0], p.bodies[0]), lambda: p.joint(p.bodies[0], p.bodies[1], fingers=1),
            lambda: p.dogbones(top, 0)):
    try:
        bad()
        assert False
    except bl.Error as e:
        assert str(e)
p.save(FOLDER + "joint.blpart")
back = bl.open(FOLDER + "joint.blpart")
assert abs(back.volume - p.volume) < 1e-6 and back.values == p.values
)"));
}

TEST_F(Python, SketchFilesOutAndIn) {
    const QString out = run(QStringLiteral(R"(
part = bl.new_part()
sk = part.sketch("Front")
sk.rectangle((0, 0), (40, 20))
sk.circle((20, 10), 5)
sk.line((0, 0), (40, 20), construction=True)
sk.export(FOLDER + "plate.svg")
sk.export(FOLDER + "plate.dxf", construction=True)
for name in ("plate.svg", "plate.dxf"):
    back = bl.new_part().sketch("Front")
    added = back.import_svg(FOLDER + name) if name.endswith(".svg") else back.import_dxf(FOLDER + name)
    print(name, len(added), back.status != "")
with open(FOLDER + "drawn.svg", "w") as f:
    f.write('<svg width="30mm" height="20mm" viewBox="0 0 30 20"><path d="M0 0h30v20H0z"/><circle cx="15" cy="10" r="4"/></svg>')
drawn = bl.new_part()
s2 = drawn.sketch("Top")
print(len(s2.import_svg(FOLDER + "drawn.svg")))
drawn.extrude(s2, 5)
print(round(drawn.bodies[0].volume))
for wrong in (lambda: sk.export(FOLDER + "plate.png"), lambda: s2.import_svg(FOLDER + "plate.dxf")):
    try:
        wrong()
    except bl.Error as x:
        print("refused:", x)
)"));
    const QStringList lines = out.split(QLatin1Char('\n'));
    EXPECT_EQ(lines.value(0), QStringLiteral("plate.svg 5 True")) << out.toStdString(); // four sides and the circle
    EXPECT_EQ(lines.value(1), QStringLiteral("plate.dxf 6 True")) << out.toStdString(); // and the construction line
    EXPECT_EQ(lines.value(2), QStringLiteral("5")) << out.toStdString();
    // A plate 30 by 20 with a hole of radius 4, 5 deep: the hole is a region of its own, left out.
    EXPECT_EQ(lines.value(3), QString::number(std::lround(5.0 * (600.0 - std::numbers::pi * 16.0)))) << out.toStdString();
    EXPECT_EQ(out.count(QStringLiteral("refused:")), 2) << out.toStdString();
}

TEST_F(Python, MotionStudies) {
    run(QStringLiteral(R"(
p = bl.new_part()
p.box(4,4,4)
p.save(FOLDER + "travel.blpart")
a = bl.new_assembly()
base = a.insert(p)
slider = a.insert(p,at=(6,0,0))
fixed = a.mate("coincident", base.plane("Front"), slider.plane("Front"))
a.mate("coincident", base.plane("Top"), slider.plane("Top"))
drive = a.mate("distance", base.plane("Right"), slider.plane("Right"), 6)
s = a.motion_study("Slide", seconds=1, fps=4)
try:
    s.motor(fixed, speed=1)
    assert False
except bl.Error:
    pass
s.motor(drive, start=6, speed=12)
assert s.run() == 5 and not s.stopped
assert abs(s.placement(2,slider)[0][0] - 12) < 1e-5
assert abs(s.values(slider,"speed")[1] - 12) < 1e-5
s.fps = 8
s.motor(drive, keys=[(0,6),(.5,10),(1,8)])
assert s.run() == 9
assert abs(s.values(slider,"distance",other=base)[4] - 10) < 1e-5
assert a.motion_studies[0].times[-1] == 1
s.export_csv(FOLDER+"travel.csv")
a = bl.new_assembly()
base = a.insert(p)
arm = a.insert(p, at=(6,0,0))
a.mate("coincident",base.plane("Front"),arm.plane("Front"))
angle = a.mate("angle",base.plane("Right"),arm.plane("Right"),0)
s = a.motion_study("Quarter turn",seconds=1,fps=4)
s.motor(angle,speed=90)
assert s.run() == 5 and abs(abs(s.values(arm,"angle")[-1])-90) < 1e-5
s.motor(angle,expression='1/(1-t)')
assert s.run() == 4 and "frame 4" in s.stopped
)"));
}

TEST_F(Python, MotionStudiesCanBeReadAndSeen) {
    run(QStringLiteral(R"(
import warnings
p = bl.new_part()
p.box(4, 4, 4)
p.save(FOLDER + "slide.blpart")
a = bl.new_assembly()
base = a.insert(p)
slider = a.insert(p, at=(6, 0, 0))
slider.name = "slider, long"
a.mate("coincident", base.plane("Front"), slider.plane("Front"))
a.mate("coincident", base.plane("Top"), slider.plane("Top"))
drive = a.mate("distance", base.plane("Right"), slider.plane("Right"), limits=(0, 10))
s = a.motion_study("Slide", seconds=1, fps=4)
def refused(what, words):
    try:
        what()
    except bl.Error as e:
        assert words in str(e), e
        return
    assert False, words
refused(lambda: s.motor(drive, speed=3, keys=[(0, 6), (1, 8)]), "speed and start do nothing")
refused(lambda: s.motor(drive, start=3, expression="t"), "speed and start do nothing")
refused(lambda: s.motor(drive, speed=3, smooth=True), "smooth is for keys")
refused(lambda: s.contact([base]), "two components or more")
refused(lambda: s.contact([base, base]), "given twice")
s.motor(drive, start=6, speed=12)
s.contact([base, slider])
motor, = s.motors
assert (motor.mate, motor.speed, motor.start, motor.keys, motor.smooth, motor.expression) == (drive, 12, 6, [], False, "")
assert s.contact_components == [base, slider] and not s.recorded
s.run()
assert s.recorded and not s.stopped and "Distance1 asks for more" in s.notes and "0.5 s" in s.notes, s.notes
s.export_csv(FOLDER + "slide.csv")
with open(FOLDER + "slide.csv") as f:
    assert f.readline().endswith('"slider, long.qw"\n')
seen = s.assembly_at(-1)
assert [round(c.position[0], 6) for c in seen.components] == [0, 10] and all(c.fixed for c in seen.components) and not seen.mates
assert slider.position[0] == 6 and not s.out_of_date
seen.close()
drive.limits = (0, 8)
assert s.out_of_date
motor.remove()
assert not s.motors and not s.recorded
)"));
}

TEST_F(Python, AssembliesRefuseWhatDoesNothing) {
    run(QStringLiteral(R"(
import warnings
p = bl.new_part()
p.box(20, 20, 20)
p.save(FOLDER + "block.blpart")
a = bl.new_assembly()
x, y = a.insert(p), a.insert(p, at=(50, 0, 0))
top = lambda c: c.faces(normal="+Z")[0]
side = lambda c: c.faces(normal="+X")[0]
def refused(what, words):
    try:
        what()
    except bl.Error as e:
        assert words in str(e), e
        return
    assert False, words
refused(lambda: a.mate("coincident", top(x), top(y), flip=True), "flip does nothing to a coincident mate")
refused(lambda: a.mate("perpendicular", top(x), side(y), aligned=True), "aligned does nothing")
refused(lambda: a.mate("lock", x, y, flip=True), "flip does nothing")
refused(lambda: a.mate("distance", side(x), side(y)), "Give the distance")
refused(lambda: a.mate("angle", side(x), side(y)), "Give the angle")
refused(lambda: a.mate("distance", side(x), side(y), 5, limits=(0, 9)), "not both")
flat = a.mate("coincident", top(x), top(y), aligned=True)
assert flat.aligned
flat.aligned = False
assert not flat.aligned and y.to_assembly((0, 0, 1), direction=True)[2] < -0.999
flat.delete()
far = a.mate("distance", side(x), side(y), limits=(0, 90))
refused(lambda: setattr(far, "value", 20), "between its limits")
refused(lambda: a.insert_standard("ISO 4762", "M6", near=(0, 0, 0)), "give the hole too")
refused(lambda: setattr(x, "name", y.name), "another component called")
b = bl.new_assembly()
b.insert(p)
second = b.insert(p, at=(50, 0, 0), fixed=True)
refused(lambda: b.mate("coincident", top(b.components[0]), side(second)), "Neither side can move")
with warnings.catch_warnings(record=True) as seen:
    warnings.simplefilter("always")
    second.drag((50, 0, 0), (80, 0, 0))
assert "is fixed" in str(seen[0].message)
other = bl.new_part()
other.box(1, 1, 1)
other.save(FOLDER + "block.blpart")     # its file now: the next save of p does not write over it
assert p.modified and not other.modified
refused(lambda: p.save(), "has no file")
p.save(FOLDER + "block again.blpart")
)"));
}

TEST_F(Python, GearsThatLockSaySo) {
    run(QStringLiteral(R"(
import warnings
p = bl.new_part()
p.cylinder(40, 5)
p.save(FOLDER + "wheel.blpart")
def train(turns, *mates):
    a = bl.new_assembly()
    wheels = a.insert_many(p, [(100 * i, 0, 0) for i in range(turns)], fixed=False)
    round_ = lambda c: c.faces(type="cylinder")[0]
    axles = a.insert_many(p, [(100 * i, 0, -20) for i in range(turns)], fixed=True)
    for w, axle in zip(wheels, axles):
        a.mate("coincident", w.faces(normal="-Z")[0], "Front")
        a.mate("concentric", round_(w), round_(axle))
    with warnings.catch_warnings(record=True) as seen:
        warnings.simplefilter("always")
        for one, other, value, flip in mates:
            a.mate("gear", round_(wheels[one]), round_(wheels[other]), value, flip=flip)
    return [str(w.message) for w in seen]
even = (40, 40)
assert not train(3, (0, 1, even, False), (1, 2, even, False))
said, = train(3, (0, 1, even, False), (1, 2, even, False), (2, 0, even, False))
assert said.startswith("Gear1, Gear2, Gear3 lock each other"), said
assert not train(3, (0, 1, even, False), (1, 2, even, False), (2, 0, even, True))
said, = train(2, (0, 1, even, False), (0, 1, (40, 20), False))
assert said.startswith("Gear1, Gear2 lock each other"), said
)"));
}

TEST_F(Python, ManyComponentsAndPatternsWithGaps) {
    run(QStringLiteral(R"(
p = bl.new_part()
p.box(20, 20, 20)
p.save(FOLDER + "block.blpart")
q = bl.new_part()
q.box(5, 5, 5)
q.save(FOLDER + "small.blpart")
a = bl.new_assembly()
many = a.insert_many(p, [(30 * i, 0, 0) for i in range(400)])
assert len(many) == 400 and many[-1].name == "block<400>" and many[0].fixed and not many[1].fixed
a.undo()
assert not a.components
quarter = ((0, -1, 0, 5), (1, 0, 0, 6), (0, 0, 1, 7))
x, y = a.insert_many([p, q], [(0, 0, 0), quarter])
assert y.matrix == quarter and y.name == "small<1>"
assert [round(v, 9) for v in y.to_part((5, 6, 7))] == [0, 0, 0]
try:
    a.insert_many([p], [(0, 0, 0), (1, 1, 1)])
    assert False
except bl.Error as e:
    assert "1 sources, 2 places" in str(e)
row = a.linear_pattern([x, y], "Right", 6, 40, skip=[2, 4])
assert len(row.copies) == 6 and row.skip == [2, 4]
row.copies[0].delete()                       # one of the first pair
assert row.skip == [(x, 1), 2, 4], row.skip
assert len(row.copies) == 5
path = FOLDER + "row.blasm"
a.save(path)
a.close()
a = bl.open(path)
row, = a.patterns
assert len(row.copies) == 5 and [s if isinstance(s, int) else s[1] for s in row.skip] == [1, 2, 4]
row.skip = []
assert len(row.copies) == 10
try:
    row.skip = [6]
    assert False
except bl.Error as e:
    assert "from 1" in str(e)
)"));
}

TEST_F(Python, MassAndClashesOfAssemblies) {
    run(QStringLiteral(R"(
import math
p = bl.new_part()
p.box(20, 20, 20)
p.save(FOLDER + "block.blpart")
sub = bl.new_assembly()
sub.insert(p)
sub.insert(p, at=(15, 0, 0))
sub.save(FOLDER + "pair.blasm")
a = bl.new_assembly()
a.insert(sub)
loose = a.insert(p, at=(5, 5, 15))
found = a.interferences(details=True)
assert [f["parts"] for f in found] == [("pair<1>/block<1>", "pair<1>/block<2>"), ("pair<1>/block<1>", "block<1>"),
                                       ("pair<1>/block<2>", "block<1>")], found
clash, = found[1]["clashes"]
assert all(math.isclose(g, w, abs_tol=1e-6) for g, w in zip(clash["size"], (15, 15, 5))), clash
whole = a.mass_properties()
loose.hidden = True
seen = a.mass_properties()
assert seen["hidden"] == 1 and math.isclose(seen["volume"], whole["volume"]) and math.isclose(whole["volume"], 24000)
)"));
}

TEST_F(Python, InertiaAboutTheCentre) {
    run(QStringLiteral(R"(
import math
p = bl.new_part()
p.box(20, 30, 40)
p.material = "Plain carbon steel"
one = p.mass_properties()
m = one["mass"]
want = (m * (30**2 + 40**2) / 12, m * (20**2 + 40**2) / 12, m * (20**2 + 30**2) / 12)
diagonal = [one["inertia"][i][i] for i in range(3)]
assert all(math.isclose(g, w, rel_tol=1e-9) for g, w in zip(sorted(diagonal), sorted(want))), (diagonal, want)
p.save(FOLDER + "bar.blpart")
a = bl.new_assembly()
a.insert(p)
a.insert(p, at=(100, 0, 0))
two = a.mass_properties()
assert math.isclose(two["mass"], 2 * m)
assert math.isclose(two["inertia"][0][0], 2 * diagonal[0], rel_tol=1e-9)
assert math.isclose(two["inertia"][1][1], 2 * (diagonal[1] + m * 50**2), rel_tol=1e-9)
)"));
}

TEST_F(Python, PartsListLengths) {
    const QString out = run(QString::fromLatin1(kPlate) + QStringLiteral(R"(
part.properties = {"Part Number": "A", "BOM Length": "2 in"}
part.save(FOLDER + "stock.blpart")
a = bl.new_assembly()
a.insert(part)
key = a.set_bom_item("Tape", 100, unit="mm", part_number="B", note="red")
a.set_bom_item("Tape", 150, unit="mm", part_number="B", id=key)
a.set_bom_item("Tape", 75, unit="mm", part_number="B")
a.set_bom_item("Glue", 2)
stock, tape, glue = a.bom(weigh=False)
assert stock["quantity"] == 50.8 and stock["unit"] == "mm"
assert tape["cuts"] == [150, 75] and tape["quantity"] == 225
assert glue["unit"] == "pieces" and glue["quantity"] == 2
for bad in (lambda: a.set_bom_item("Tape", -1, unit="mm"), lambda: a.set_bom_item("Glue", 1.5),
            lambda: a.remove_bom_item("bad"), lambda: setattr(part, "properties", {"BOM Length": "0 mm"})):
    try:
        bad()
        assert False
    except bl.Error:
        pass
assert len(a.bom_items) == 3 and part.properties["BOM Length"] == "2 in"
a.remove_bom_item(key)
print(a.bom()[1]["quantity"], len(a.bom_items))
)"));
    EXPECT_EQ(out.trimmed(), QStringLiteral("75.0 2"));
}

TEST_F(Python, AssemblyWithMatesAndBom) {
    const QString out = run(QString::fromLatin1(kPlate) + QStringLiteral(R"(
try:
    bl.new_assembly().insert(part)
except bl.Error as e:
    print("refused:", e)
part.save(FOLDER + "plate.blpart")
assembly = bl.new_assembly()
a = assembly.insert(part)
b = assembly.insert(FOLDER + "plate.blpart", at=(200, 30, 90))
assembly.mate("coincident", a.faces(normal="+Z")[0], b.faces(normal="-Z")[0])
assembly.mate("coincident", a.faces(normal="+X")[0], b.faces(normal="+X")[0])
assembly.mate("distance", a.faces(normal="+Y")[0], b.faces(normal="+Y")[0], 5)
print(a.fixed, b.freedom, [round(v, 6) + 0.0 for v in b.position][::2], abs(round(b.position[1], 6)))
try:
    assembly.mate("concentric", a.faces(normal="+X")[0], b.faces(normal="+X")[0])
except bl.Error as e:
    print("refused:", e)
print(len(assembly.mates), assembly.bom()[0]["quantity"], assembly.interferences())
assembly.save(FOLDER + "two.blasm")
assembly.export(FOLDER + "two.step")
)"));
    const QStringList lines = out.split(QLatin1Char('\n'));
    EXPECT_TRUE(lines.value(0).startsWith(QStringLiteral("refused: Save"))) << out.toStdString();
    EXPECT_EQ(lines.value(1), QStringLiteral("True 0 [0.0, 20.0] 5.0"));
    EXPECT_TRUE(lines.value(2).startsWith(QStringLiteral("refused:")));
    EXPECT_EQ(lines.value(3), QStringLiteral("3 2 []"));
    EXPECT_TRUE(assembly::loadAssembly(folder.filePath(QStringLiteral("two.blasm"))).ok);
}

TEST_F(Python, ComponentPatternsAndMirrors) {
    const QString out = run(QString::fromLatin1(kPlate) + QStringLiteral(R"(
part.save(FOLDER + "plate.blpart")
assembly = bl.new_assembly()
a = assembly.insert(part)
b = assembly.insert(FOLDER + "plate.blpart", at=(0, 0, 50))
row = assembly.linear_pattern(b, a.faces(normal="+X")[0], 3, 150)
print(row.name, row.kind, [round(c.position[0]) for c in row.copies], row.copies[0].pattern == row, b.pattern)
ring = assembly.circular_pattern([b], a.faces(type="cylinder", radius=5)[0], 4)
print(len(ring.copies), sorted({round(c.position[2]) for c in ring.copies}))
mirrored = assembly.mirror(b, a.faces(normal="+X")[0])
print(mirrored.kind, [round(v) + 0 for v in mirrored.copies[0].position], repr(mirrored.message))
row.count = 4
print(len(assembly.components), [c.name for c in row.copies][-1])
for wrong in (lambda: setattr(row.copies[0], "fixed", False), lambda: setattr(row, "skip", [4]),
              lambda: assembly.circular_pattern(b, a.faces(normal="+Z")[0], 3), lambda: assembly.linear_pattern(row.copies[0], "Top", 2, 5)):
    try:
        wrong()
    except bl.Error as e:
        print("refused:", e)
assembly.save(FOLDER + "patterns.blasm")
ring.delete()
print(len(assembly.patterns), len(assembly.components))
b.delete()
print(len(assembly.patterns), len(assembly.components))
import warnings
odd = bl.new_part()  # the same on neither side of any of its planes: a boss off the middle, standing up
s = odd.sketch(on="Front")
s.rectangle_center((0, 0), width=40, height=30)
odd.extrude(s, depth=10)
s = odd.sketch(on="Front")
s.circle((12, 7), 3)
odd.extrude(s, depth=25)
odd.save(FOLDER + "odd.blpart")
o = assembly.insert(FOLDER + "odd.blpart", at=(30, 0, 0))
with warnings.catch_warnings(record=True) as said:
    warnings.simplefilter("always")
    turned = assembly.mirror(o, "Right")
print([round(v) + 0 for v in turned.copies[0].position], len(said), "turned over" in turned.message)
)"));
    const QStringList lines = out.split(QLatin1Char('\n'));
    EXPECT_EQ(lines.value(0), QStringLiteral("ComponentPattern1 linear [150, 300] True None")) << out.toStdString();
    EXPECT_EQ(lines.value(1), QStringLiteral("3 [50]")) << out.toStdString();
    EXPECT_EQ(lines.value(2), QStringLiteral("mirror [100, 0, 50] ''")) << out.toStdString(); // 50 beyond the face at x 50
    EXPECT_EQ(lines.value(3), QStringLiteral("9 plate<2> #4")) << out.toStdString(); // 2 + 3 + 3 + 1
    EXPECT_EQ(out.count(QStringLiteral("refused:")), 4) << out.toStdString();
    EXPECT_EQ(lines.value(8), QStringLiteral("2 6")) << out.toStdString();
    EXPECT_EQ(lines.value(9), QStringLiteral("0 1")) << out.toStdString();
    EXPECT_EQ(lines.value(10), QStringLiteral("[-30, 0, 0] 1 True")) << out.toStdString();
    const assembly::LoadedAssembly saved = assembly::loadAssembly(folder.filePath(QStringLiteral("patterns.blasm")));
    ASSERT_TRUE(saved.ok);
    EXPECT_EQ(saved.model.components.size(), 2u); // the copies are made again, not stored
    EXPECT_EQ(saved.model.patterns.size(), 3u);
}

TEST_F(Python, SharePartAndAssemblyLocally) {
    run(QStringLiteral(R"(
from pathlib import Path
p = bl.new_part()
p.box(50, 30, 10)
p.save(FOLDER + "block.blpart")
a = bl.new_assembly()
a.insert(p)
a.insert(p, at=(75, 0, 0))
for name, document in (("block", p), ("pair", a)):
    view = Path(FOLDER) / (name + ".blview")
    document.share(str(view))
    data = view.read_bytes()
    assert data.startswith(b"BLVIEW") and b"block.blpart" not in data
    try:
        document.share(FOLDER + "block.blpart")
        assert False
    except bl.Error:
        pass
)"));
}

TEST_F(Python, StandardPartsGoInHoles) {
    const QString out = run(QStringLiteral(R"(
families = bl.standard_parts()
print(len(families), families[1]["standard"], families[1]["sizes"][3], families[3]["has_length"])
plate = bl.new_part()
s = plate.sketch(on="Top")
s.rectangle_center((0, 0), width=60, height=40)
s.circle((-15, 0), 3.3)
s.circle((15, 0), 4.2)
plate.extrude(s, depth=12)
plate.save(FOLDER + "plate.blpart")
assembly = bl.new_assembly()
p = assembly.insert(FOLDER + "plate.blpart")
assembly.save(FOLDER + "bolted.blasm")
hole = p.faces(type="cylinder", radius=3.3)[0]
screw = assembly.insert_standard("socket head", hole=hole)
nut = assembly.insert_standard("ISO 4032", hole=hole, near=(-15, -20, 0))
washer = assembly.insert_standard("washer", hole=p.faces(type="cylinder", radius=4.2)[0])
pin = assembly.insert_standard("ISO 8734", "6", 20, at=(50, 0, 0))
inch = assembly.insert_standard("ASME B18.3", "1/4-20", "3/4", at=(80, 0, 0))
print([c.name for c in assembly.components[1:]])
print([round(v) + 0 for v in screw.position], [round(v) + 0 for v in nut.position], [round(v) + 0 for v in washer.position])
print(len(assembly.mates), {m.state for m in assembly.mates})
for wrong in (lambda: assembly.insert_standard("rivet"), lambda: assembly.insert_standard("ISO 4762"),
              lambda: assembly.insert_standard("ISO 4762", "M7", 20), lambda: assembly.insert_standard("ISO 4762", hole=p.faces(normal="+Y")[0])):
    try:
        wrong()
    except bl.Error as e:
        print("refused:", e)
)"));
    const QStringList lines = out.split(QLatin1Char('\n'));
    EXPECT_EQ(lines.value(0), QStringLiteral("11 ISO 4762 M6 False")) << out.toStdString();
    EXPECT_EQ(lines.value(1), QStringLiteral("['ISO 4762 M6x20<1>', 'ISO 4032 M6<1>', 'ISO 7089 M8<1>', 'ISO 8734 6x20<1>', "
                                             "'ASME B18.3 1/4-20 x 3/4<1>']"))
        << out.toStdString();
    // The screw's head on the plate's top (12 up), the nut under it, the washer on the top.
    EXPECT_EQ(lines.value(2), QStringLiteral("[-15, 18, 0] [-15, 0, 0] [15, 12, 0]")) << out.toStdString();
    EXPECT_EQ(lines.value(3), QStringLiteral("6 {'ok'}")) << out.toStdString();
    EXPECT_EQ(out.count(QStringLiteral("refused:")), 4) << out.toStdString();
    EXPECT_TRUE(QFileInfo::exists(folder.filePath(QStringLiteral("Standard Parts/ISO 4762 M6x20.blpart"))));
}

TEST_F(Python, MechanicalMatesAndLimits) {
    const QString out = run(QStringLiteral(R"(
import math
plate = bl.new_part()
s = plate.sketch(on="Front")
s.rectangle_center((15, 0), 80, 50)
p = plate.extrude(s, 5)
plate.hole(face=p.end_cap, positions=[(0, 0), (30, 0)], diameter=6)
plate.save(FOLDER + "plate.blpart")
def gear(radius, name):
    g = bl.new_part()
    s = g.sketch(on="Front")
    s.circle((0, 0), radius=radius)
    disk = g.extrude(s, 4)
    s = g.sketch(on=disk.start_cap)
    s.circle((0, 0), radius=3)
    g.extrude(s, 10)
    g.save(FOLDER + name)
gear(10, "small.blpart")
gear(20, "big.blpart")
a = bl.new_assembly()
base = a.insert(FOLDER + "plate.blpart", fixed=True)
g1 = a.insert(FOLDER + "small.blpart", at=(0, 0, 20))
g2 = a.insert(FOLDER + "big.blpart", at=(30, 0, 20))
for g, x in ((g1, 0), (g2, 30)):
    a.mate("concentric", base.face_at((x, 0, 2.5)), g.faces(radius=3)[0])
    a.mate("coincident", base.faces(normal="+Z")[0], g.faces(normal="-Z")[0])
m = a.mate("gear", g1.faces(radius=10)[0], g2.faces(radius=20)[0])
def angle(c):
    t = c.matrix
    return round(math.degrees(math.atan2(t[1][0], t[0][0])), 6) + 0
print(m.type, m.value, m.state, g1.freedom, g2.freedom)
g1.rotate((0, 0, 1), 60)
print(angle(g1), angle(g2))
m.flip = True
m.value = (10, 30)
g2.rotate((0, 0, 1), 30)
print(angle(g1), angle(g2))
a.save(FOLDER + "gears.blasm")

leaf = bl.new_part()
s = leaf.sketch(on="Front")
s.rectangle_center((20, 0), 40, 10)
s.circle((0, 0), radius=3)
leaf.extrude(s, 4)
leaf.save(FOLDER + "leaf.blpart")
h = bl.new_assembly()
l1 = h.insert(FOLDER + "leaf.blpart", fixed=True)
l2 = h.insert(FOLDER + "leaf.blpart", at=(0, 0, 4))
hinge = h.mate("hinge", l1.faces(radius=3)[0], l2.faces(radius=3)[0], limits=(-30, 30))
h.mate("coincident", l1.faces(normal="+Z")[0], l2.faces(normal="-Z")[0])
l2.rotate((0, 0, 1), 20)
print(hinge.type, hinge.limits, angle(l2))
l2.rotate((0, 0, 1), 40)
print(angle(l2))
hinge.limits = None
l2.rotate((0, 0, 1), 40)
print(angle(l2))
for wrong in (lambda: h.mate("gear", l1.faces(radius=3)[0], l2.faces(radius=3)[0], 5),
              lambda: h.mate("screw", l1.faces(radius=3)[0], l2.faces(radius=3)[0], 0),
              lambda: h.mate("coincident", l1.faces(normal="+Z")[0], l2.faces(normal="-Z")[0], limits=(0, 1)),
              lambda: h.mate("distance", l1.faces(normal="+Z")[0], l2.faces(normal="-Z")[0], limits=(5, 1)),
              lambda: h.mate("cam", l1.faces(normal="+Z")[0], l2.faces(normal="-Z")[0])):
    try:
        wrong()
    except bl.Error as e:
        print("refused:", str(e)[:40])
)"));
    const QStringList lines = out.split(QLatin1Char('\n'));
    EXPECT_EQ(lines.value(0), QStringLiteral("gear (20.0, 40.0) ok 1 1")) << out.toStdString();
    EXPECT_EQ(lines.value(1), QStringLiteral("60.0 -30.0")) << out.toStdString(); // half as far, the other way
    EXPECT_EQ(lines.value(2), QStringLiteral("150.0 0.0")) << out.toStdString(); // 1:3, the same way
    EXPECT_TRUE(lines.value(3).startsWith(QStringLiteral("hinge (-30.0, 30.0) "))) << out.toStdString();
    // Its angle counts round the first leaf's axis: turned 20 and then 40 more, it stops at a limit.
    const double turned = lines.value(3).section(QLatin1Char(' '), -1).toDouble();
    EXPECT_NEAR(std::abs(turned), 20.0, 1e-6);
    EXPECT_NEAR(std::abs(lines.value(4).toDouble()), 30.0, 1e-6) << out.toStdString();
    EXPECT_NEAR(std::abs(lines.value(5).toDouble()), 70.0, 1e-6) << out.toStdString();
    EXPECT_EQ(out.count(QStringLiteral("refused:")), 5) << out.toStdString();
}

TEST_F(Python, SlotAndCamMates) {
    const QString out = run(QStringLiteral(R"(
import math
plate = bl.new_part()
s = plate.sketch(on="Front")
s.rectangle_center((0, 0), 100, 40)
plate.extrude(s, 5)
s = plate.sketch(on="Front")
s.slot((-30, 0), (30, 0), 10)
plate.extrude(s, 5, cut=True)
plate.save(FOLDER + "slotted.blpart")
pin = bl.new_part()
s = pin.sketch(on="Front")
s.circle((0, 0), radius=5)
pin.extrude(s, 6)
pin.save(FOLDER + "pin.blpart")
cam = bl.new_part()
s = cam.sketch(on="Front")
s.slot((-20, 0), (20, 0), 30)
cam.extrude(s, 6)
cam.save(FOLDER + "cam.blpart")
def at(c):
    return tuple(round(c.matrix[i][3], 6) + 0 for i in range(3))

a = bl.new_assembly()
base = a.insert(FOLDER + "slotted.blpart", fixed=True)
p = a.insert(FOLDER + "pin.blpart", at=(3, 2, 0))
m = a.mate("slot", p.faces(radius=5)[0], base.face_at((0, 5, 2.5)))
print(m.type, m.state, p.freedom, at(p))
p.drag(at(p), (60, 10, 0))
print(at(p))

c = bl.new_assembly()
body = c.insert(FOLDER + "cam.blpart", fixed=True)
roller = c.insert(FOLDER + "pin.blpart", at=(5, 30, 0))
m = c.mate("cam", body.face_at((0, 15, 3)), roller.faces(radius=5)[0])
print(m.type, m.state, roller.freedom)
for to in ((0, 40, 0), (40, 10, 0), (-50, 0, 0)):
    roller.drag(at(roller), to)
    x, y, z = at(roller)
    print(round(abs(y) if abs(x) <= 20 else math.hypot(abs(x) - 20, y), 6))
for wrong in (lambda: a.mate("slot", p.faces(radius=5)[0], base.face_at((50, 0, 2.5))),
              lambda: c.mate("cam", body.faces(normal="+Z")[0], roller.faces(type="plane")[0])):
    try:
        wrong()
    except bl.Error as e:
        print("refused:", str(e)[:30])
)"));
    EXPECT_EQ(out.toStdString(), std::string("slot ok 3 (3.0, 0.0, 0.0)\n"
                                  "(30.0, 0.0, 0.0)\n" // stopped by the slot's end
                                  "cam ok 3\n"
                                  "20.0\n20.0\n20.0\n" // the roller's centre 15 + 5 from the cam's centre line
                                  "refused: Slot2 (unsupported): This is n\n"
                                  "refused: Cam2 (unsupported): Cam does n\n"));
}

TEST_F(Python, ExplodedViewsAndTheirDrawings) {
    const QString out = run(QStringLiteral(R"(
base = bl.new_part()
s = base.sketch()
s.rectangle_center((0, 0), 60, 60)
plate = base.extrude(s, 20)
base.hole(face=plate.end_cap, positions=[(0, 0)], diameter=10)
base.save(FOLDER + "base.blpart")
pin = bl.new_part()
s = pin.sketch()
s.circle((0, 0), radius=5)
pin.extrude(s, 40)
pin.save(FOLDER + "pin.blpart")
a = bl.new_assembly()
b = a.insert(FOLDER + "base.blpart")
p = a.insert(FOLDER + "pin.blpart", at=(0, 0, 80))
a.mate("concentric", b.faces(radius=5)[0], p.faces(type="cylinder")[0])
a.mate("coincident", b.faces(normal="+Z")[0], p.faces(normal="-Z")[0])
up = a.exploded_view([(p, b.faces(normal="+Z")[0], 50)], name="Lifted")
up.add_step(p, "Right", 30)
print(up.name, up.shown, [round(v) + 0 for v in p.exploded], [round(v) + 0 for v in p.position], len(a.explode_lines))
print([(len(c), d) for c, d in up.steps])
a.save(FOLDER + "lifted.blasm")
a.collapse()
print(a.exploded, [round(v) + 0 for v in p.exploded], a.explode_lines)
up.explode()
up.remove_step(-1)
print(a.exploded == up, [round(v) + 0 for v in p.exploded])
for wrong in (lambda: a.exploded_view([(p, p.faces(type="cylinder")[0].edges()[0], 10, 5)]),
              lambda: up.add_step([], "Top", 5), lambda: up.remove_step(4)):
    try:
        wrong()
    except (bl.Error, TypeError, IndexError) as e:
        print("refused:", type(e).__name__)
d = bl.new_drawing()
v = d.view(FOLDER + "lifted.blasm", exploded="Lifted", scale=1)
w = d.view(FOLDER + "lifted.blasm", at=(100, 100), scale=1)
print(v.exploded, v.explode_lines, w.exploded, w.explode_lines)
up.delete()
print(a.exploded_views, a.exploded)
)"));
    const QStringList lines = out.split(QLatin1Char('\n'));
    EXPECT_EQ(lines.value(0), QStringLiteral("Lifted True [30, 0, 50] [0, 0, 20] 2")) << out.toStdString();
    EXPECT_EQ(lines.value(1), QStringLiteral("[(1, 50.0), (1, 30.0)]")) << out.toStdString();
    EXPECT_EQ(lines.value(2), QStringLiteral("None [0, 0, 0] []")) << out.toStdString();
    EXPECT_EQ(lines.value(3), QStringLiteral("True [0, 0, 50]")) << out.toStdString();
    EXPECT_EQ(out.count(QStringLiteral("refused:")), 3) << out.toStdString();
    EXPECT_TRUE(out.contains(QStringLiteral("Lifted 2 None 0"))) << out.toStdString();
    EXPECT_TRUE(out.contains(QStringLiteral("[] None"))) << out.toStdString();
}

TEST_F(Python, ErrorsAreReportedWithTheirLine) {
    const QString script = write(QStringLiteral("broken.py"), "import helper\nprint(helper.NAME)\nraise ValueError('nope')\n");
    write(QStringLiteral("helper.py"), "NAME = 'first'\n");
    Interpreter& python = Interpreter::instance();
    EXPECT_EQ(python.runFile(script), 1);
    EXPECT_EQ(s_output, QStringLiteral("first\n"));
    EXPECT_TRUE(s_errors.contains(QStringLiteral("broken.py\", line 3"))) << s_errors.toStdString();
    EXPECT_TRUE(s_errors.contains(QStringLiteral("ValueError: nope")));
    EXPECT_FALSE(s_errors.contains(QStringLiteral("<brokenliquid>"))) << s_errors.toStdString();
    // Changed modules beside the script are read again.
    write(QStringLiteral("helper.py"), "NAME = 'second, longer'\n");
    s_output.clear();
    python.runFile(script);
    EXPECT_EQ(s_output, QStringLiteral("second, longer\n"));
    EXPECT_FALSE(QDir(folder.filePath(QStringLiteral("__pycache__"))).exists());

    EXPECT_EQ(python.runFile(folder.filePath(QStringLiteral("missing.py"))), 1);
    EXPECT_EQ(python.runFile(write(QStringLiteral("exit.py"), "import sys\nsys.exit(int(sys.argv[1]))\n"), {QStringLiteral("7")}), 7);
    EXPECT_EQ(python.runFile(write(QStringLiteral("syntax.py"), "if True print(1)\n")), 1);
    EXPECT_TRUE(s_errors.contains(QStringLiteral("SyntaxError"))) << s_errors.toStdString();
}

TEST_F(Python, ParamsAndPlainTextParts) {
    const QString script = write(QStringLiteral("family.py"), R"(import brokenliquid as bl, os
print(sorted(bl.params.items()))
part = bl.new_part()
part.box(bl.params.get("width", 40), 30, 10)
path = os.path.join(os.path.dirname(__file__), "family%s.blpart" % len(bl.params))
part.save(path, text=True)
part.close()
opened = bl.open(path)
with open(path, encoding="utf-8") as f:
    print(f.read(1), round(opened.bodies[0].volume))
opened.save(text=False)
opened.close()
with open(path, "rb") as f:
    print(f.read(2))
)");
    Interpreter& python = Interpreter::instance();
    ASSERT_EQ(python.runFile(script, {}, {QStringLiteral("width=55"), QStringLiteral("name = lid"), QStringLiteral("scale=1.5")}), 0)
        << s_errors.toStdString();
    EXPECT_EQ(s_output, QStringLiteral("[('name', 'lid'), ('scale', 1.5), ('width', 55)]\n{ 16500\nb'PK'\n"));
    s_output.clear();
    ASSERT_EQ(python.runFile(script), 0) << s_errors.toStdString(); // none the next time
    EXPECT_TRUE(s_output.startsWith(QStringLiteral("[]\n{ 12000\n"))) << s_output.toStdString();
}

TEST_F(Python, ClosedDocumentsAndDeletedThingsSaySo) {
    const QString out = run(QString::fromLatin1(kPlate) + QStringLiteral(R"(
hole = part.feature("Hole1")
hole.delete()
for use in (lambda: hole.name, lambda: part.feature("Hole1")):
    try:
        use()
    except (bl.Error, KeyError) as e:
        print(type(e).__name__)
print(repr(hole).startswith("<Feature: "))
part.close()
print(part.open)
try:
    part.volume
except bl.Error as e:
    print(e)
print(repr(sk), repr(base), repr(rect))
)"));
    EXPECT_EQ(out, QStringLiteral("Error\nKeyError\nTrue\nFalse\nThe document has been closed.\n"
                                  "<Sketch: The document has been closed.> <Feature: The document has been closed.> "
                                  "<Rectangle: The document has been closed.>\n"));
}

// A value of the wrong kind is a TypeError in words, not pybind11's C++ type names.
TEST_F(Python, WrongKindsOfValuesSaySo) {
    const QString out = run(QString::fromLatin1(kPlate) + QStringLiteral(R"(
for call in (lambda: part.face_at(None), lambda: part.shell("top", 1), lambda: sk.dimension(rect.width, base)):
    try:
        call()
    except TypeError as e:
        print(e)
)"));
    EXPECT_EQ(out, QStringLiteral("A list of numbers is needed here, not None.\n"
                                  "A face is needed here, not text.\n"
                                  "A number is needed here, not a Feature.\n"));
}

TEST_F(Python, ConsoleTakesStatementsLineByLine) {
    Interpreter& python = Interpreter::instance();
    const auto push = [&](const char* text) { return python.push(QString::fromLatin1(text)); };
    EXPECT_EQ(push("1 + 1"), Interpreter::Push::Done);
    EXPECT_EQ(s_output, QStringLiteral("2\n"));
    EXPECT_EQ(push("for i in range(2):"), Interpreter::Push::More);
    EXPECT_EQ(push("    print(i)"), Interpreter::Push::More);
    EXPECT_EQ(push(""), Interpreter::Push::Done);
    EXPECT_EQ(s_output, QStringLiteral("2\n0\n1\n"));
    EXPECT_EQ(push("def f():"), Interpreter::Push::More);
    python.clearPushed();
    EXPECT_EQ(push("bl.new_part().title"), Interpreter::Push::Done);
    EXPECT_TRUE(s_output.endsWith(QStringLiteral("'Part1'\n"))) << s_output.toStdString();
    EXPECT_EQ(push("1 +"), Interpreter::Push::Done);
    EXPECT_TRUE(s_errors.contains(QStringLiteral("SyntaxError")));
    EXPECT_EQ(push("undefined_name"), Interpreter::Push::Done);
    EXPECT_TRUE(s_errors.contains(QStringLiteral("NameError")));
    EXPECT_EQ(push("help(bl.Part.fillet)"), Interpreter::Push::Done);
    EXPECT_TRUE(s_output.contains(QStringLiteral("radius"))) << s_errors.toStdString();
    EXPECT_EQ(python.complete(QStringLiteral("x = bl.new_par")), QStringList{QStringLiteral("bl.new_part")});
    EXPECT_TRUE(python.complete(QStringLiteral("bl.")).contains(QStringLiteral("bl.active")));
    EXPECT_TRUE(python.complete(QStringLiteral("nothing.like_it")).isEmpty());
    EXPECT_EQ(push("exit(3)"), Interpreter::Push::Exit);
    EXPECT_EQ(python.exitCode(), 3);
}

TEST_F(Python, EndlessScriptsCanBeStopped) {
    static std::atomic<int> asked;
    asked = 0;
    Interpreter& python = Interpreter::instance();
    python.setInterrupt([] { return ++asked > 5; }); // not at the start
    EXPECT_EQ(python.runText(QStringLiteral("while True: pass")), 1);
    python.setInterrupt({});
    EXPECT_EQ(s_errors, QStringLiteral("Stopped.\n"));
    EXPECT_EQ(python.runText(QStringLiteral("print('still there')")), 0);
    EXPECT_EQ(s_output, QStringLiteral("still there\n"));
}

TEST_F(Python, UsesTheBundledLibraryOnly) {
    EXPECT_EQ(run(QStringLiteral(R"(
import ctypes, csv, datetime, decimal, hashlib, json, math, os, sqlite3, ssl, sys, tomllib, urllib.request, zipfile
home = os.path.normcase(os.path.join(os.path.dirname(sys.executable or ""), "python"))
print(all("python" in os.path.basename(p) or "DLLs" in p for p in sys.path), sys.flags.utf8_mode)
)")),
              QStringLiteral("True 1\n"));
}

// Every example of docs/PYTHON.md runs, in order and as one script, since some go on from the ones
// before them; the files they open are made first.
TEST_F(Python, TheGuidesExamplesRun) {
    QFile guide(QStringLiteral(BL_DOCS "/PYTHON.md"));
    ASSERT_TRUE(guide.open(QIODevice::ReadOnly | QIODevice::Text));
    QStringList examples;
    bool inside = false;
    QTextStream lines(&guide);
    while (!lines.atEnd()) {
        const QString line = lines.readLine();
        if (inside && line.startsWith(QStringLiteral("```"))) {
            inside = false;
        } else if (inside) {
            examples.last() += line + QLatin1Char('\n');
        } else if (line.trimmed() == QStringLiteral("```python")) {
            inside = true;
            examples.append(QString());
        }
    }
    ASSERT_GE(examples.size(), 6);
    run(QStringLiteral(R"(
import os
os.chdir(FOLDER)
bracket = bl.new_part()
sk = bracket.sketch()
sk.dimension(sk.circle((0, 0), radius=10), 20)
bracket.extrude(sk, 5)
bracket.save("bracket.blpart")
base = bl.new_part()
sk = base.sketch()
sk.rectangle_center((0, 0), 60, 60)
plate = base.extrude(sk, 20)
base.hole(face=plate.end_cap, positions=[(0, 0)], diameter=10)
base.hole(face=plate.end_cap, positions=[(20, 20)], diameter=6.6)
base.save("base.blpart")
pin = bl.new_part()
sk = pin.sketch()
sk.circle((0, 0), radius=5)
pin.extrude(sk, 40)
pin.save("pin.blpart")
)"));
    // The first n of them, as one script; 0 when it ran.
    const auto runFirst = [&](qsizetype n) {
        s_errors.clear();
        return Interpreter::instance().runText(QStringLiteral("import brokenliquid as bl\nimport os\nos.chdir(r'%1')\n").arg(folder.path()) +
                                               examples.mid(0, n).join(QLatin1Char('\n')));
    };
    if (runFirst(examples.size()) != 0) {
        for (qsizetype n = 1; n <= examples.size(); ++n) { // which one
            if (runFirst(n) != 0) {
                ADD_FAILURE() << "example " << n << " of docs/PYTHON.md:\n" << examples[n - 1].toStdString() << s_errors.toStdString();
                break;
            }
        }
    }
    for (const char* made : {"plate.blpart", "plate.pdf", "bracket-40.step", "bracket-80.step"}) {
        EXPECT_TRUE(QFileInfo::exists(folder.filePath(QLatin1String(made)))) << made;
    }
}

// The reference part of docs/PYTHON.md is what scripts/python_reference.py writes from the module.
TEST_F(Python, TheGuidesReferenceIsCurrent) {
    QFile guide(QStringLiteral(BL_DOCS "/PYTHON.md"));
    ASSERT_TRUE(guide.open(QIODevice::ReadOnly));
    const QByteArray before = guide.readAll().replace("\r\n", "\n");
    const QString copy = write(QStringLiteral("PYTHON.md"), before);
    ASSERT_EQ(Interpreter::instance().runFile(QStringLiteral(BL_DOCS "/../scripts/python_reference.py"), {copy}), 0)
        << s_errors.toStdString();
    QFile written(copy);
    ASSERT_TRUE(written.open(QIODevice::ReadOnly));
    EXPECT_TRUE(written.readAll() == before)
        << "the API changed: blcli run scripts/python_reference.py docs/PYTHON.md";
}

TEST_F(Python, PluginsAreFoundRunAndReadAgain) {
    write(QStringLiteral("plugins/gears/plugin.toml"),
          "name = 'Gears'\nversion = '1.2'\n[[commands]]\nid = 'spur'\ntext = 'Spur Gear'\ncall = 'main:spur'\n");
    write(QStringLiteral("plugins/gears/main.py"), "from . import sizes\ndef spur():\n    print('teeth', sizes.TEETH)\n");
    write(QStringLiteral("plugins/gears/sizes.py"), "TEETH = 12\n");
    write(QStringLiteral("plugins/future/plugin.toml"), "name = 'Future'\nbrokenliquid = '99.0'\n");
    write(QStringLiteral("plugins/torn/plugin.toml"), "name = \n");
    write(QStringLiteral("plugins/notes.txt"), "no plugin");
    Interpreter& python = Interpreter::instance();
    const std::vector<Interpreter::Plugin> found = python.findPlugins(folder.filePath(QStringLiteral("plugins")));
    ASSERT_EQ(found.size(), 3u);
    EXPECT_TRUE(found[0].error.contains(QStringLiteral("99.0"))) << found[0].error.toStdString();
    EXPECT_EQ(found[1].name, QStringLiteral("Gears"));
    ASSERT_EQ(found[1].commands.size(), 1u) << found[1].error.toStdString();
    EXPECT_EQ(found[1].commands[0].id, QStringLiteral("gears.spur"));
    EXPECT_FALSE(found[2].error.isEmpty());
    EXPECT_TRUE(python.runPlugin(found[1], found[1].commands[0])) << s_errors.toStdString();
    EXPECT_EQ(s_output, QStringLiteral("teeth 12\n"));
    write(QStringLiteral("plugins/gears/sizes.py"), "TEETH = 24\n");
    EXPECT_TRUE(python.runPlugin(found[1], found[1].commands[0])) << s_errors.toStdString();
    EXPECT_EQ(s_output, QStringLiteral("teeth 12\nteeth 24\n"));
    // An older file in place of a newer one is a change too.
    write(QStringLiteral("plugins/gears/sizes.py"), "TEETH = 36\n");
    QFile sizes(folder.filePath(QStringLiteral("plugins/gears/sizes.py")));
    ASSERT_TRUE(sizes.open(QIODevice::ReadWrite));
    ASSERT_TRUE(sizes.setFileTime(QDateTime::currentDateTime().addYears(-1), QFileDevice::FileModificationTime));
    sizes.close();
    EXPECT_TRUE(python.runPlugin(found[1], found[1].commands[0])) << s_errors.toStdString();
    EXPECT_TRUE(s_output.endsWith(QStringLiteral("teeth 24\nteeth 36\n"))) << s_output.toStdString();
    write(QStringLiteral("plugins/gears/main.py"), "def other(): pass\n");
    EXPECT_FALSE(python.runPlugin(found[1], found[1].commands[0]));
    EXPECT_TRUE(s_errors.contains(QStringLiteral("AttributeError"))) << s_errors.toStdString();
    EXPECT_TRUE(python.findPlugins(folder.filePath(QStringLiteral("nowhere"))).empty());

    // What the user allows: every file, and nothing Python writes beside them.
    const QString gears = folder.filePath(QStringLiteral("plugins/gears"));
    EXPECT_EQ(found[1].files, (QStringList{QStringLiteral("main.py"), QStringLiteral("plugin.toml"), QStringLiteral("sizes.py")}));
    EXPECT_EQ(found[1].hash.size(), 64);
    const QString now = Interpreter::pluginHash(gears);
    EXPECT_NE(now, found[1].hash); // main.py changed above
    write(QStringLiteral("plugins/gears/__pycache__/main.cpython-314.pyc"), "compiled");
    EXPECT_EQ(Interpreter::pluginHash(gears), now);
    write(QStringLiteral("plugins/gears/data/teeth.csv"), "12\n");
    QStringList files;
    const QString withData = Interpreter::pluginHash(gears, &files);
    EXPECT_NE(withData, now);
    EXPECT_TRUE(files.contains(QStringLiteral("data/teeth.csv")));
    // The same bytes under another name are another plugin.
    ASSERT_TRUE(QFile::rename(folder.filePath(QStringLiteral("plugins/gears/data/teeth.csv")),
                              folder.filePath(QStringLiteral("plugins/gears/data/teeth2.csv"))));
    EXPECT_NE(Interpreter::pluginHash(gears), withData);
}
