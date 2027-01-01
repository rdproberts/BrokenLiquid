// The MCP server assistants model through (PLAN.md 6.13): its messages, its tools, and a real
// headless session behind them.

#include "bench/Acceptance.h"
#include "mcp/Headless.h"
#include "mcp/Server.h"
#include "mcp/Window.h"

#include <QDir>
#include <QFile>
#include <QImage>
#include <QTemporaryDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QGuiApplication>
#include <QLocalSocket>
#include <QThread>
#include <QUuid>

#include <gtest/gtest.h>

#include <atomic>
#include <cstdio>
#include <memory>
#include <vector>

using namespace bl;

namespace {

// Pictures have letters on them, and letters need the platform's fonts, as in blcli.
void needFonts() {
    if (!QCoreApplication::instance()) {
        static int argc = 1;
        static char name[] = "bl_tests";
        static char* argv[] = {name, nullptr};
        static auto* app = new QGuiApplication(argc, argv);
        (void)app;
    }
}

TEST(Mcp, LinesAreReadWhole) {
    const std::vector<QByteArray> lines = {QByteArray("{\"id\": 1}"), QByteArray("a\0b\0", 4), QByteArray(), QByteArray(1, '\0'),
                                           QByteArray(65534, 'x'), QByteArray(65535, 'y'), QByteArray(200000, 'z'), QByteArray("last")};
    for (const bool ended : {true, false}) { // the last one with and without a line end
        const std::unique_ptr<std::FILE, int (*)(std::FILE*)> file(std::tmpfile(), &std::fclose);
        ASSERT_TRUE(file);
        for (size_t i = 0; i < lines.size(); ++i) {
            const QByteArray out = lines[i] + (ended || i + 1 < lines.size() ? "\n" : "");
            std::fwrite(out.constData(), 1, static_cast<size_t>(out.size()), file.get());
        }
        std::rewind(file.get());
        for (const QByteArray& line : lines) {
            const auto read = mcp::readLine(file.get());
            ASSERT_TRUE(read);
            EXPECT_EQ(read->size(), line.size());
            EXPECT_TRUE(*read == line);
        }
        EXPECT_FALSE(mcp::readLine(file.get()));
    }
}

// Remembers what the tools asked it for.
class FakeBackend : public mcp::Backend {
public:
    mcp::Reply python(const QString& code) override {
        ran.push_back(code);
        return {QStringLiteral("printed"), code.contains(QLatin1String("fail")), {}};
    }
    mcp::Reply picture(const mcp::Shot& shot) override {
        views.push_back(shot.view);
        sizes.push_back(shot.size);
        keeps.push_back(shot.keep);
        return {QStringLiteral("seen"), false, QByteArray("PNG")};
    }
    QString where() const override { return QStringLiteral("in a test"); }

    std::vector<QString> ran, views;
    std::vector<int> sizes;
    std::vector<bool> keeps;
};

QJsonObject send(mcp::Server& server, const QJsonObject& message) {
    const QByteArray answer = server.handle(QJsonDocument(message).toJson(QJsonDocument::Compact));
    return QJsonDocument::fromJson(answer).object();
}

QJsonObject call(mcp::Server& server, const QString& tool, const QJsonObject& arguments = {}) {
    return send(server, {{"jsonrpc", "2.0"}, {"id", 7}, {"method", "tools/call"}, {"params", QJsonObject{{"name", tool}, {"arguments", arguments}}}})
        .value("result")
        .toObject();
}

QString textOf(const QJsonObject& result) {
    QString text;
    for (const QJsonValue& c : result.value("content").toArray()) {
        if (c.toObject().value("type").toString() == QLatin1String("text")) {
            text += c.toObject().value("text").toString();
        }
    }
    return text;
}

} // namespace

TEST(Mcp, Initializes) {
    FakeBackend backend;
    mcp::Server server(backend, {});
    const QJsonObject asked = send(server, {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"},
                                            {"params", QJsonObject{{"protocolVersion", "2025-06-18"}, {"capabilities", QJsonObject{}}}}});
    EXPECT_EQ(asked.value("id").toInt(), 1);
    const QJsonObject result = asked.value("result").toObject();
    EXPECT_EQ(result.value("protocolVersion").toString(), QStringLiteral("2025-06-18")); // as asked
    EXPECT_EQ(result.value("serverInfo").toObject().value("name").toString(), QStringLiteral("brokenliquid"));
    EXPECT_TRUE(result.value("capabilities").toObject().contains("tools"));
    EXPECT_TRUE(result.value("instructions").toString().contains(QLatin1String("in a test")));

    // A version it does not know is answered with the newest it does.
    const QJsonObject newer = send(server, {{"jsonrpc", "2.0"}, {"id", "two"}, {"method", "initialize"},
                                            {"params", QJsonObject{{"protocolVersion", "2099-01-01"}}}});
    EXPECT_EQ(newer.value("id").toString(), QStringLiteral("two"));
    EXPECT_EQ(newer.value("result").toObject().value("protocolVersion").toString(), QStringLiteral("2025-11-25"));
}

TEST(Mcp, AnswersWhatNeedsAnAnswer) {
    FakeBackend backend;
    mcp::Server server(backend, {});
    EXPECT_TRUE(server.handle(R"({"jsonrpc":"2.0","method":"notifications/initialized"})").isEmpty());
    EXPECT_TRUE(server.handle(R"({"jsonrpc":"2.0","id":3,"result":{}})").isEmpty()); // an answer to nothing it asked
    EXPECT_EQ(send(server, {{"jsonrpc", "2.0"}, {"id", 4}, {"method", "ping"}}).value("result").toObject(), QJsonObject());

    const auto code = [&](const QByteArray& message) {
        return QJsonDocument::fromJson(server.handle(message)).object().value("error").toObject().value("code").toInt();
    };
    EXPECT_EQ(code("{not json"), -32700);
    EXPECT_EQ(code("[1, 2]"), -32600);
    EXPECT_EQ(code(R"({"jsonrpc":"2.0","id":5,"method":"resources/list"})"), -32601);
    EXPECT_EQ(code(R"({"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"format_disk"}})"), -32602);
}

TEST(Mcp, ListsItsTools) {
    const QJsonArray tools = mcp::Server::toolList().value("tools").toArray();
    QStringList names;
    for (const QJsonValue& t : tools) {
        const QJsonObject tool = t.toObject();
        names << tool.value("name").toString();
        EXPECT_FALSE(tool.value("description").toString().isEmpty());
        EXPECT_EQ(tool.value("inputSchema").toObject().value("type").toString(), QStringLiteral("object"));
    }
    EXPECT_EQ(names, (QStringList{"python", "inspect", "api_reference", "picture"}));
}

TEST(Mcp, ToolsGoToTheBackend) {
    FakeBackend backend;
    mcp::Server server(backend, QStringLiteral("# Ref\n\n## A\n\nfillet rounds edges.\n\n### B\n\nchamfer cuts them.\n"));
    QJsonObject r = call(server, "python", {{"code", "print(1)"}});
    EXPECT_EQ(textOf(r), QStringLiteral("printed"));
    EXPECT_FALSE(r.value("isError").toBool());
    ASSERT_EQ(backend.ran.size(), 1u);
    EXPECT_EQ(backend.ran[0], QStringLiteral("print(1)"));
    EXPECT_TRUE(call(server, "python", {{"code", "fail"}}).value("isError").toBool());
    EXPECT_TRUE(call(server, "python").value("isError").toBool()); // no code
    EXPECT_EQ(backend.ran.size(), 2u);

    call(server, "inspect");
    ASSERT_EQ(backend.ran.size(), 3u);
    EXPECT_TRUE(backend.ran[2].contains(QLatin1String("_bl_inspect")));

    EXPECT_TRUE(textOf(call(server, "api_reference")).contains(QLatin1String("chamfer cuts")));
    const QString found = textOf(call(server, "api_reference", {{"search", "FILLET"}}));
    EXPECT_TRUE(found.startsWith(QLatin1String("## A")));
    EXPECT_FALSE(found.contains(QLatin1String("chamfer")));
    EXPECT_TRUE(textOf(call(server, "api_reference", {{"search", "loft"}})).contains(QLatin1String("Nothing")));

    r = call(server, "picture", {{"view", "top"}, {"size", 1200}});
    const QJsonArray content = r.value("content").toArray();
    ASSERT_EQ(content.size(), 2);
    EXPECT_EQ(content[0].toObject().value("type").toString(), QStringLiteral("image"));
    EXPECT_EQ(QByteArray::fromBase64(content[0].toObject().value("data").toString().toLatin1()), QByteArray("PNG"));
    EXPECT_EQ(backend.views.back(), QStringLiteral("top"));
    EXPECT_EQ(backend.sizes.back(), 1200);
    EXPECT_FALSE(backend.keeps.back()); // fitted unless asked
    EXPECT_TRUE(call(server, "picture", {{"view", "sideways"}}).value("isError").toBool());
    EXPECT_TRUE(call(server, "picture", {{"fit", "tight"}}).value("isError").toBool());
    for (const QJsonValue& size : {QJsonValue(5000), QJsonValue(199), QJsonValue(1e12), QJsonValue(400.5), QJsonValue("big")}) {
        EXPECT_TRUE(call(server, "picture", {{"size", size}}).value("isError").toBool()); // refused, not drawn at another size
    }
    EXPECT_EQ(backend.views.size(), 1u);
    call(server, "picture", {{"fit", "keep"}});
    ASSERT_EQ(backend.keeps.size(), 2u);
    EXPECT_TRUE(backend.keeps.back());
}

class McpAcceptance : public testing::TestWithParam<const char*> {};

TEST_P(McpAcceptance, Phase8) {
    needFonts();
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    QFile script(QStringLiteral(BL_ACCEPTANCE_DIR "/%1.py").arg(QLatin1String(GetParam())));
    ASSERT_TRUE(script.open(QIODevice::ReadOnly));
    const QString code = QStringLiteral("FOLDER = r'%1/'\n").arg(folder.path()) + QString::fromUtf8(script.readAll());
    mcp::HeadlessBackend backend;
    mcp::Server server(backend, {});
    const auto reply = call(server, "python", {{"code", code}});
    ASSERT_FALSE(reply.value("isError").toBool()) << textOf(reply).toStdString();
    EXPECT_FALSE(textOf(reply).trimmed().isEmpty());
}
INSTANTIATE_TEST_SUITE_P(Boards, McpAcceptance, testing::Values("controller"),
                         [](const auto& info) { return std::string(info.param); });
INSTANTIATE_TEST_SUITE_P(Models, McpAcceptance, testing::ValuesIn(bl::bench::acceptanceNames),
                         [](const auto& info) { return std::string(info.param); });

#ifndef _WIN32
// Where a folder can be deleted while a program works in it.
TEST(Mcp, InspectWithoutAWorkingFolder) {
    const QString before = QDir::currentPath();
    {
        QTemporaryDir gone;
        ASSERT_TRUE(QDir::setCurrent(gone.path()));
    }
    mcp::HeadlessBackend backend;
    mcp::Server server(backend, {});
    const auto reply = call(server, "inspect");
    QDir::setCurrent(before.isEmpty() ? QDir::rootPath() : before);
    EXPECT_FALSE(reply.value("isError").toBool()) << textOf(reply).toStdString();
    EXPECT_TRUE(textOf(reply).contains(QLatin1String("give whole paths"))) << textOf(reply).toStdString();
}
#endif

TEST(Mcp, AHeadlessSession) {
    needFonts();
    mcp::HeadlessBackend backend;
    mcp::Server server(backend, {});

    // Names stay from one call to the next; a last expression is printed; input() reads nothing.
    EXPECT_FALSE(backend.python(QStringLiteral("x = 6")).error);
    EXPECT_EQ(backend.python(QStringLiteral("x * 7")).text.trimmed(), QStringLiteral("42"));
    const mcp::Reply waiting = backend.python(QStringLiteral("input()"));
    EXPECT_TRUE(waiting.error);
    EXPECT_TRUE(waiting.text.contains(QLatin1String("EOFError"))) << waiting.text.toStdString();
    const mcp::Reply wrong = backend.python(QStringLiteral("bl.new_part().extrude(None, 5)"));
    EXPECT_TRUE(wrong.error);
    EXPECT_TRUE(wrong.text.contains(QLatin1String("Error"))) << wrong.text.toStdString();

    const mcp::Reply built = backend.python(QStringLiteral(
        "part = bl.new_part()\n"
        "sk = part.sketch('Front')\n"
        "sk.rectangle_center((0, 0), width=40, height=20)\n"
        "base = part.extrude(sk, depth=10, name='Base')\n"));
    ASSERT_FALSE(built.error) << built.text.toStdString();
    // Wrong arguments are named, with how it is called, in place of the signature of the C++ function.
    for (const auto& [code, reason] : {std::pair("part.extrude(sk, 5, colour=3)", "colour"),
                                       std::pair("part.linear_pattern(base, 'X', 20, 3.5)", "'count' is a whole number, not 3.5"),
                                       std::pair("part.box(10, 10)", "height")}) {
        const QString text = backend.python(QString::fromLatin1(code)).text;
        EXPECT_TRUE(text.contains(QLatin1String(reason)) && text.contains(QLatin1String("Use: part."))) << text.toStdString();
        EXPECT_FALSE(text.contains(QLatin1String("incompatible function arguments"))) << text.toStdString();
    }
    const QString seen = textOf(call(server, "inspect"));
    EXPECT_TRUE(seen.contains(QLatin1String("(active)"))) << seen.toStdString();
    EXPECT_TRUE(seen.contains(QLatin1String("Base (extrude): ok"))) << seen.toStdString();
    EXPECT_TRUE(seen.contains(QLatin1String("8000 mm3"))) << seen.toStdString();
    EXPECT_TRUE(seen.contains(QLatin1String("40 x 20 x 10 mm"))) << seen.toStdString();
    EXPECT_TRUE(seen.startsWith(QLatin1String("Working folder (where relative paths start): "))) << seen.toStdString();
    EXPECT_FALSE(backend.python(QStringLiteral("'_bl_inspect' in dir()")).text.contains(QLatin1String("True"))); // nothing left behind

    const mcp::Reply front = backend.picture({QStringLiteral("front"), 300});
    ASSERT_FALSE(front.error) << front.text.toStdString();
    const QImage image = QImage::fromData(front.png, "PNG");
    ASSERT_EQ(image.size(), QSize(300, 300));
    const QColor background = image.pixelColor(299, 0);
    EXPECT_NE(image.pixelColor(150, 150), background); // the part is in the middle
    // Seen from the front, 40 wide and 20 high: the middle row is covered further than the middle column.
    int across = 0, down = 0;
    for (int i = 0; i < 300; ++i) {
        across += image.pixelColor(i, 150) != background;
        down += image.pixelColor(150, i) != background;
    }
    EXPECT_NEAR(static_cast<double>(across) / down, 2.0, 0.3);

    // A box far to the right: kept framing leaves the first one as large as it was, fitting makes
    // room for both.
    const auto heightOf = [](const mcp::Reply& r, int column) {
        const QImage picture = QImage::fromData(r.png, "PNG");
        const QColor empty = picture.pixelColor(picture.width() - 1, 0);
        int covered = 0;
        for (int i = 0; i < picture.height(); ++i) {
            covered += picture.pixelColor(column, i) != empty;
        }
        return covered;
    };
    ASSERT_FALSE(backend.python(QStringLiteral("part.box(20, 20, 20, at=(200, 0))")).error);
    const mcp::Reply kept = backend.picture({QStringLiteral("front"), 300, true});
    ASSERT_FALSE(kept.error) << kept.text.toStdString();
    EXPECT_NEAR(heightOf(kept, 150), down, 2);
    const mcp::Reply fitted = backend.picture({QStringLiteral("front"), 300});
    int tallest = 0;
    for (int column = 0; column < 300; column += 5) {
        tallest = std::max(tallest, heightOf(fitted, column));
    }
    EXPECT_GT(tallest, 0);
    EXPECT_LT(tallest, down / 2);

    EXPECT_FALSE(backend.python(QStringLiteral("part.close()")).error);
    EXPECT_TRUE(backend.picture({QStringLiteral("iso"), 300}).error); // nothing open
}

// What the session has named does not get in the way of inspect, long lists end with what is missing, and an
// answer cut short says by how much once.
TEST(Mcp, InspectIsOnItsOwn) {
    mcp::HeadlessBackend backend;
    mcp::Server server(backend, {});
    ASSERT_FALSE(backend.python(QStringLiteral("type = 'counterbore'\nprint = len = None\n"
                                               "part = bl.new_part()\npart.box(200, 24, 6)\n"
                                               "for i in range(17):\n"
                                               "    part.cylinder(5, 6, cut=True, at=(10 * i - 80, 0), name='Valve' + str(i))\n"
                                               "part.set_value('Valve16.Diameter', 7)\n"))
                     .error);
    const QJsonObject reply = call(server, "inspect");
    EXPECT_FALSE(reply.value("isError").toBool()) << textOf(reply).toStdString();
    EXPECT_TRUE(textOf(reply).contains(QLatin1String("Valve16.Diameter = 7"))) << textOf(reply).toStdString();
    EXPECT_EQ(backend.python(QStringLiteral("type")).text.trimmed(), QStringLiteral("'counterbore'"));

    ASSERT_FALSE(backend.python(QStringLiteral("del print, len")).error);
    const QString cut = textOf(call(server, "python", {{"code", "print('#' * 90000, end='')"}}));
    EXPECT_EQ(cut.count(QLatin1String("characters left out")), 1);
    EXPECT_TRUE(cut.contains(QStringLiteral("(%1 characters left out").arg(90000 - cut.count(QLatin1Char('#')))))
        << cut.mid(cut.indexOf(QLatin1String("\n...")), 120).toStdString();
    EXPECT_FALSE(backend.python(QStringLiteral("part.close()")).error);
}

TEST(Mcp, InspectTellsOfConnectionPoints) {
    mcp::HeadlessBackend backend;
    mcp::Server server(backend, {});
    ASSERT_FALSE(backend.python(QStringLiteral("part = bl.new_part()\npart.box(30, 10, 8)\n"
                                               "part.connection_point((0, 0, 8), 'Z', last=(10, 0, 8), per_row=5, name='J1', pins=['GND'])\n"
                                               "part.clip_point((0, 20, 0), 'X', largest=6)")).error);
    const QString seen = textOf(call(server, "inspect"));
    for (const char* words : {"J1: at (0, 0, 8), wires leave along (0, 0, 1), 5 pins 1 to 5, 1=GND",
                              "Clip1: at (0, 20, 0), wires both ways along (1, 0, 0), holds 6 mm"}) {
        EXPECT_TRUE(seen.contains(QLatin1String(words))) << words << "\n" << seen.toStdString();
    }
    EXPECT_FALSE(backend.python(QStringLiteral("part.close()")).error);
}

TEST(Mcp, InspectTellsOfWiringProjects) {
    mcp::HeadlessBackend backend;
    mcp::Server server(backend, {});
    ASSERT_FALSE(backend.python(QStringLiteral("d = bl.new_electrical()\nj = d.add_device('J1', 'Plug')\n"
                                               "p = d.add_pin(j, '1', 'Supply', 'input')\n"
                                               "d.add_wire(p, '', 'W12')\nd.name_signal(p, 'Feed')")).error);
    const QString seen = textOf(call(server, "inspect"));
    for (const char* words : {"Wiring Project", "J1 Plug", "J1 pin 1 Supply input", "W12: J1 pin 1 to open", "Feed: J1 pin 1"}) {
        EXPECT_TRUE(seen.contains(QLatin1String(words))) << words << "\n" << seen.toStdString();
    }
    EXPECT_FALSE(backend.python(QStringLiteral("d.close()")).error);
}

TEST(Mcp, InspectListsBoardPartsAndPinNets) {
    mcp::HeadlessBackend backend;
    mcp::Server server(backend, {});
    ASSERT_FALSE(backend.python(QStringLiteral(
        "p = bl.new_part()\n"
        "p.board([(1,0,0),(2,30,0),(3,30,20),(4,0,20)], 1.6, placements=[dict("
        "reference='J1',value='Header',at=(5,6),box=((-1,-2),(1,2)),height=5,pins=[('1','Sense',(0,0))])])")).error);
    const QString seen = textOf(call(server, "inspect"));
    EXPECT_TRUE(seen.contains("J1 Header")) << seen.toStdString();
    EXPECT_TRUE(seen.contains("1=Sense")) << seen.toStdString();
    EXPECT_FALSE(backend.python(QStringLiteral("p.close()")).error);
}

TEST(Mcp, InspectTellsOfCircuitBoards) {
    needFonts();
    mcp::HeadlessBackend backend;
    mcp::Server server(backend, {});
    ASSERT_FALSE(backend.python(QStringLiteral("board = bl.new_board()\npage = board.page(1)\n"
                                               "r = page.place('resistor', at=(50, 80), value='10k')\n"
                                               "page.label('SDA', at=r.pins['1'])")).error);
    const QString seen = textOf(call(server, "inspect"));
    for (const char* words : {"Circuit Board", "Page 1", "R1: 10k, symbol resistor", "SDA: R1 pin 1", "R1 pin 2"}) {
        EXPECT_TRUE(seen.contains(QLatin1String(words))) << words << "\n" << seen.toStdString();
    }
    EXPECT_FALSE(backend.picture({QStringLiteral("iso"), 400}).png.isEmpty());

    const mcp::Reply laid = backend.python(QStringLiteral(
        "s = page.place('resistor', at=(50, 120), footprint='one')\n"
        "page.label('SDA', at=s.pins['1'])\n"
        "board.add_footprint({'name': 'one', 'pads': [{'number': '1', 'shape': 'circle', 'at': [0, 0], 'size': 1}]})\n"
        "r.footprint = 'one'\n"
        "board.place('R1', at=(5, 6), angle=30)"));
    ASSERT_FALSE(laid.error) << laid.text.toStdString();
    const QString half = textOf(call(server, "inspect"));
    for (const char* words : {"R1: at (5, 6), 30 degrees, top", "Not on the board yet", "1.6 mm thick; 0 tracks, 0 vias, 0 areas"}) {
        EXPECT_TRUE(half.contains(QLatin1String(words))) << words << "\n" << half.toStdString();
    }
    ASSERT_FALSE(backend.python(QStringLiteral("board.place('R2', at=(9, 6))")).error);
    const QString open = textOf(call(server, "inspect"));
    EXPECT_TRUE(open.contains(QLatin1String("SDA: (5, 6) to (9, 6)")) || open.contains(QLatin1String("SDA: (9, 6) to (5, 6)")))
        << open.toStdString();
    EXPECT_FALSE(open.contains(QLatin1String("Not on the board yet")));
    EXPECT_FALSE(backend.python(QStringLiteral("board.close()")).error);
}

// One document, a part of a list and what has a word in it; what an assembly's parts weigh, which of its files need
// a look, and what its motion studies hold.
TEST(Mcp, InspectAndPictureOneDocument) {
    needFonts();
    QTemporaryDir folder;
    mcp::HeadlessBackend backend;
    mcp::Server server(backend, {});
    const mcp::Reply built = backend.python(QStringLiteral(
        "import os\n"
        "F = r'%1/'\n"
        "os.makedirs(F + 'job'); os.makedirs(F + 'library')\n"
        "plate = bl.new_part()\n"
        "plate.box(100, 100, 10)\n"
        "plate.material = ('Steel', 8)\n"
        "plate.save(F + 'job/plate.blpart')\n"
        "pin = bl.new_part()\n"
        "pin.cylinder(5, 20)\n"
        "pin.save(F + 'library/pin.blpart')\n"
        "a = bl.new_assembly()\n"
        "a.insert(plate, fixed=True)\n"
        "for i in range(12): a.insert(pin, at=(8 * i, 0, 10))\n"
        "study = a.motion_study('Swing')\n"
        "a.set_bom_item('Tape', 30, unit='mm')\n"
        "a.set_bom_item('Glue', 2)\n"
        "a.save(F + 'job/top.blasm')\n"
        "plate.box(10, 10, 60)\n").arg(folder.path()));
    ASSERT_FALSE(built.error) << built.text.toStdString();

    const QString whole = textOf(call(server, "inspect", {{"document", "TOP.blasm"}}));
    EXPECT_FALSE(whole.contains(QLatin1String("Part \""))) << whole.toStdString();
    EXPECT_TRUE(whole.contains(QLatin1String("13 components of 2 files"))) << whole.toStdString();
    EXPECT_TRUE(whole.contains(QLatin1String("Tape: 30 mm (cuts in mm: 30)"))) << whole.toStdString();
    EXPECT_TRUE(whole.contains(QLatin1String("Glue: 2 pieces"))) << whole.toStdString();
    EXPECT_TRUE(whole.contains(QLatin1String("Steel"))) << whole.toStdString();
    EXPECT_TRUE(whole.contains(QLatin1String("Swing: "))) << whole.toStdString();
    EXPECT_TRUE(whole.contains(QLatin1String("not run yet"))) << whole.toStdString();
    EXPECT_TRUE(whole.contains(QLatin1String("changes that are not saved"))) << whole.toStdString();
    EXPECT_TRUE(whole.contains(QLatin1String("is outside the folder of top"))) << whole.toStdString();

    const QString some = textOf(call(server, "inspect", {{"document", "top"}, {"find", "PIN"}, {"from", 3}, {"count", 4}}));
    EXPECT_TRUE(some.contains(QLatin1String("12 of 13 have \"pin\""))) << some.toStdString();
    EXPECT_TRUE(some.contains(QLatin1String("3 to 6 of 12"))) << some.toStdString();
    EXPECT_TRUE(some.contains(QLatin1String("inspect with from=7"))) << some.toStdString();
    EXPECT_EQ(some.count(QLatin1String("way")), 4) << some.toStdString();

    const QJsonObject nobody = call(server, "inspect", {{"document", "nobody"}});
    EXPECT_TRUE(nobody.value("isError").toBool());
    EXPECT_TRUE(textOf(nobody).contains(QLatin1String("No open document is called nobody"))) << textOf(nobody).toStdString();
    EXPECT_TRUE(call(server, "inspect", {{"count", 0}}).value("isError").toBool());

    // The picture of a document that is not the active one, which stays so; a quick one is the same view.
    ASSERT_FALSE(backend.python(QStringLiteral("a.activate()")).error);
    const auto shot = [&](const QString& document, bool coarse) {
        const mcp::Reply r = backend.picture({QStringLiteral("front"), 300, false, coarse, document});
        EXPECT_FALSE(r.error) << r.text.toStdString();
        return QImage::fromData(r.png, "PNG");
    };
    const QImage active = shot({}, false), pin = shot(QStringLiteral("pin"), false);
    EXPECT_FALSE(active.isNull() || pin.isNull());
    EXPECT_NE(active, pin);
    EXPECT_EQ(shot(QStringLiteral("top"), false), active);
    EXPECT_EQ(shot({}, true).size(), active.size());
    EXPECT_EQ(backend.python(QStringLiteral("bl.active() == a")).text.trimmed(), QStringLiteral("True"));
    EXPECT_TRUE(backend.picture({QStringLiteral("front"), 300, false, false, QStringLiteral("nobody")}).error);
}

// An assembly is pictured as the window shows it: in its exploded view, with the explode lines.
TEST(Mcp, PicturesShowTheExplodedView) {
    needFonts();
    QTemporaryDir folder;
    mcp::HeadlessBackend backend;
    const mcp::Reply built = backend.python(QStringLiteral(
        "F = r'%1/'\n"
        "base = bl.new_part()\n"
        "base.box(60, 60, 10)\n"
        "base.save(F + 'base.blpart')\n"
        "pin = bl.new_part()\n"
        "pin.box(10, 10, 20)\n"
        "pin.save(F + 'pin.blpart')\n"
        "a = bl.new_assembly()\n"
        "b = a.insert(F + 'base.blpart')\n"
        "p = a.insert(F + 'pin.blpart', at=(0, 10, 0))\n"
        "a.mate('coincident', b.faces(normal='+Y')[0], p.faces(normal='-Y')[0])\n").arg(folder.path()));
    ASSERT_FALSE(built.error) << built.text.toStdString();
    const auto picture = [&backend] {
        const mcp::Reply r = backend.picture({QStringLiteral("front"), 400});
        EXPECT_FALSE(r.error) << r.text.toStdString();
        return QImage::fromData(r.png, "PNG");
    };
    const auto orange = [](const QImage& image) {
        int count = 0;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const QColor c = image.pixelColor(x, y);
                // Drawn smooth: shades of it, but not the red of the X arrow.
                count += c.red() > 150 && c.green() > 70 && c.green() < c.red() - 30 && c.blue() < c.green();
            }
        }
        return count;
    };
    const QImage together = picture();
    EXPECT_LT(orange(together), 10); // a few smooth edges of the X arrow at most
    const mcp::Reply apart = backend.python(QStringLiteral("a.exploded_view([(p, b.faces(normal='+Y')[0], 80)])\nprint(len(a.explode_lines))"));
    ASSERT_FALSE(apart.error) << apart.text.toStdString();
    ASSERT_EQ(apart.text.trimmed(), QStringLiteral("1"));
    const QImage exploded = picture();
    EXPECT_NE(exploded, together);
    EXPECT_GT(orange(exploded), 60); // the explode line
}

namespace {

// Stands in for the BrokenLiquid window on a thread of its own: answers "window ran <code>", and
// goes away when asked to run "close".
class FakeWindow : public QThread {
public:
    explicit FakeWindow(QString name) : m_name(std::move(name)) {}
    std::atomic<bool> listening{false};

protected:
    void run() override {
        QLocalServer server;
        listening = server.listen(m_name);
        if (!listening || !server.waitForNewConnection(10000)) {
            return;
        }
        std::unique_ptr<QLocalSocket> socket(server.nextPendingConnection());
        // What came before the socket was taken is there already: waitForReadyRead waits for more.
        while (socket->canReadLine() || socket->waitForReadyRead(10000)) {
            while (socket->canReadLine()) {
                const QJsonObject request = QJsonDocument::fromJson(socket->readLine()).object();
                const QString code = request.value("code").toString();
                if (code == QLatin1String("close")) {
                    socket->disconnectFromServer();
                    return;
                }
                const mcp::Reply reply{QStringLiteral("window ran ") + code, false, {}};
                socket->write(QJsonDocument(mcp::toJson(reply)).toJson(QJsonDocument::Compact) + '\n');
                socket->waitForBytesWritten(5000);
            }
        }
    }

private:
    QString m_name;
};

} // namespace

TEST(Mcp, WorksInTheWindowWhileItIsOpen) {
    const QString name = QStringLiteral("bl-test-") + QUuid::createUuid().toString(QUuid::Id128);
    qputenv("BL_MCP_WINDOW", name.toUtf8());
    struct Unset {
        ~Unset() { qunsetenv("BL_MCP_WINDOW"); }
    } unset;
    EXPECT_EQ(mcp::windowServerName(), name);
    {
        mcp::AutoBackend alone;
        EXPECT_TRUE(alone.where().contains(QLatin1String("without a window")));
    }

    FakeWindow window(name);
    window.start();
    for (int i = 0; i < 200 && !window.listening; ++i) {
        QThread::msleep(10);
    }
    ASSERT_TRUE(window.listening);
    mcp::AutoBackend backend;
    EXPECT_TRUE(backend.where().contains(QLatin1String("window the user has open")));
    const mcp::Reply first = backend.python(QStringLiteral("1 + 1"));
    EXPECT_FALSE(first.error);
    EXPECT_EQ(first.text, QStringLiteral("window ran 1 + 1"));

    // The window closes while it works: the assistant is told, and the rest is done headless.
    const mcp::Reply lost = backend.python(QStringLiteral("close"));
    EXPECT_TRUE(lost.error);
    EXPECT_TRUE(lost.text.contains(QLatin1String("closed"))) << lost.text.toStdString();
    window.wait(5000);
    const mcp::Reply after = backend.python(QStringLiteral("6 * 7"));
    EXPECT_FALSE(after.error) << after.text.toStdString();
    EXPECT_EQ(after.text.trimmed(), QStringLiteral("42"));
    EXPECT_TRUE(backend.where().contains(QLatin1String("without a window")));
}
