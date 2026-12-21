#include "assistant/Conversation.h"
#include "assistant/DemoServer.h"
#include "core/Settings.h"
#include "doc/Document.h"
#include "mcp/Headless.h"
#include "python/Host.h"
#include "python/Interpreter.h"

#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTimer>
#include <QUuid>
#include <gtest/gtest.h>

namespace bl::assistant {
namespace {

void application() {
    if (!QCoreApplication::instance()) {
        static int argc = 1;
        static char name[] = "bl_tests";
        static char* argv[] = {name, nullptr};
        static auto* app = new QGuiApplication(argc, argv);
        (void)app;
    }
}

QByteArray call(const QString& name, const QString& args) {
    const QJsonObject f{{"name", name}, {"arguments", args}};
    const QJsonArray calls{QJsonObject{{"id", "call"}, {"type", "function"}, {"function", f}}};
    const QJsonObject message{{"tool_calls", calls}};
    return QJsonDocument(QJsonObject{{"choices", QJsonArray{QJsonObject{{"message", message}}}}})
        .toJson(QJsonDocument::Compact);
}

const QByteArray finalText = R"({"choices":[{"message":{"content":"Done"}}]})";

class Assistant : public testing::Test {
protected:
    static void SetUpTestSuite() { application(); }
    DemoServer server;
    Connection transport;
    mcp::HeadlessBackend backend;
    mcp::Server tools{backend, "Guide"};
    Conversation chat{transport, tools};
    Config config{server.address(), "test"};
    QString text, note;
    bool done = false;

    void run() {
        QEventLoop loop;
        done = false;
        text.clear();
        chat.piece = [this](const QString& piece) { text += piece; };
        chat.finished = [&](const QString& message) {
            done = true;
            note = message;
            loop.quit();
        };
        QTimer::singleShot(4000, &loop, &QEventLoop::quit);
        chat.send(config, "Make a part");
        if (!done) loop.exec();
        ASSERT_TRUE(done);
        EXPECT_FALSE(chat.busy());
    }
};

TEST_F(Assistant, Box) {
    server.box();
    run();
    ASSERT_EQ(server.requests.size(), 3);
    EXPECT_TRUE(server.requests.front()["stream"].toBool());
    EXPECT_EQ(server.requests.front()["tools"].toArray().size(), 4);
    EXPECT_EQ(server.paths.front(), "/chat/completions");
    EXPECT_TRUE(text.contains("Checked"));
    EXPECT_TRUE(note.isEmpty());
    EXPECT_TRUE(QJsonDocument(server.requests.back()).toJson().contains("24000"));
    EXPECT_FALSE(server.authenticated);
}

TEST_F(Assistant, FragmentsAndRecovery) {
    server.queue(R"(data: {"choices":[{"delta":{"content":"One","tool_calls":[{"index":0,"id":"x","function":{"name":"api_","arguments":"{"}}]}}]}

data: {"choices":[{"delta":{"content":" two","tool_calls":[{"index":1,"id":"y","function":{"name":"python","arguments":"bad"}},{"index":0,"function":{"name":"reference","arguments":"}"}}]},"finish_reason":"tool_calls"}]}

data: [DONE]

 )", 200, true);
    server.queue(finalText);
    run();
    EXPECT_EQ(text, "One twoDone");
    ASSERT_EQ(server.requests.size(), 2);
    const auto history = server.requests.back()["messages"].toArray();
    ASSERT_EQ(history.size(), 5);
    EXPECT_EQ(history.at(3).toObject()["content"].toString(), "Guide");
    EXPECT_TRUE(history.at(4).toObject()["content"].toString().contains("JSON"));
    EXPECT_EQ(history.at(4).toObject()["tool_call_id"].toString(), "y");
}

TEST_F(Assistant, LimitAndStop) {
    config.limit = 1;
    server.queue(call("api_reference", "{}"));
    run();
    EXPECT_TRUE(note.contains("limit"));
    EXPECT_EQ(server.requests.size(), 1);
    server.queue("data: {\"choices\":[{\"delta\":{\"content\":\"First\"}}]}\r\n\r\n", 200, true);
    QTimer::singleShot(100, &chat, [&] { chat.stop(); });
    run();
    EXPECT_TRUE(note.contains("Stopped"));
    config.limit = 25;
    server.queue(call("python", R"({"code":"import time\np=bl.new_part()\np.box(10,10,10)\nt=time.monotonic()\nwhile time.monotonic()-t < 2: pass"})"));
    // Stop in the loop. Under emulation the first poll can arrive before the box exists.
    chat.pump = [&] {
        auto* host = python::Interpreter::instance().host();
        auto* part = host ? qobject_cast<doc::Document*>(host->active()) : nullptr;
        if (part && !part->model().bodies.empty()) {
            chat.stop();
        }
    };
    run();
    EXPECT_TRUE(note.contains("Stopped"));
    EXPECT_FALSE(chat.runningTool());
    chat.pump = {};
    server.queue(call("inspect", "{}"));
    server.queue(finalText);
    run();
    EXPECT_EQ(text, "Done");
    EXPECT_TRUE(QJsonDocument(server.requests.back()).toJson().contains("1000"));
}

TEST_F(Assistant, ErrorsAndSetup) {
    auto address = config.base;
    config.base = QUrl();
    run();
    EXPECT_FALSE(note.isEmpty());
    EXPECT_TRUE(server.requests.isEmpty());
    config.base = address;
    for (int code : {401, 403, 404, 429, 503, 200}) {
        server.queue("not json", code);
        run();
        EXPECT_FALSE(note.isEmpty());
    }
    config.timeout = 1;
    server.queue("", 200, true);
    run();
    EXPECT_TRUE(note.contains("timed out"));
    server.queue(finalText);
    run();
    EXPECT_EQ(text, "Done");
    server.close();
    run();
    EXPECT_FALSE(note.isEmpty());
}

TEST_F(Assistant, Pictures) {
    struct Image : mcp::Backend {
        mcp::Reply python(const QString&) override { return {}; }
        mcp::Reply picture(const QString&, int, bool) override { return {"ok", false, "png"}; }
        QString where() const override { return "here"; }
    } image;
    mcp::Server t(image, {});
    Conversation c(transport, t);
    for (bool pictures : {false, true}) {
        config.pictures = pictures;
        server.queue(call("picture", "{}"));
        server.queue(finalText);
        QEventLoop loop;
        QByteArray shown;
        c.tool = [&](auto, auto, auto, QByteArray png) { shown = png; };
        c.finished = [&](const QString& why) { EXPECT_TRUE(why.isEmpty()); loop.quit(); };
        QTimer::singleShot(3000, &loop, &QEventLoop::quit);
        c.send(config, "Show");
        loop.exec();
        ASSERT_FALSE(c.busy());
        EXPECT_EQ(shown, "png");
        EXPECT_EQ(QJsonDocument(server.requests.back()).toJson().contains("data:image/png;base64,"), pictures);
    }
}

TEST_F(Assistant, KeyAndModels) {
    QTemporaryDir folder;
    Settings settings;
    const auto file = folder.filePath("options.json");
    settings.load(file.toStdWString());
    config.base.setPath("/" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QByteArray key = QUuid::createUuid().toByteArray();
    ASSERT_TRUE(saveKey(config.base, key));
    EXPECT_TRUE(keyFor(config.base) == key);
    config.write(settings);
    EXPECT_TRUE(settings.save());
    QFile saved(file);
    ASSERT_TRUE(saved.open(QIODevice::ReadOnly));
    EXPECT_FALSE(saved.readAll().contains(key));
    server.queue(R"({"data":[{"id":"example"}]})");
    QEventLoop loop;
    QStringList models;
    transport.models(config, keyFor(config.base), [&](QStringList list, QString error) {
        EXPECT_TRUE(error.isEmpty());
        models = list;
        loop.quit();
    });
    QTimer::singleShot(3000, &loop, &QEventLoop::quit);
    loop.exec();
    EXPECT_TRUE(saveKey(config.base, {}));
    EXPECT_TRUE(keyFor(config.base).isEmpty());
    EXPECT_TRUE(server.authenticated);
    EXPECT_EQ(models, QStringList{"example"});
    EXPECT_TRUE(config.local());
    config.base.setHost("192.0.2.1");
    EXPECT_FALSE(config.local());
    EXPECT_EQ(config.consent(settings), 0);
    config.remember(settings, -1);
    EXPECT_EQ(config.consent(settings), -1);
    config.remember(settings, 1);
    EXPECT_EQ(config.consent(settings), 1);
    config.base.setPort(2999);
    EXPECT_EQ(config.consent(settings), 0);
}

TEST_F(Assistant, Writes) {
    QTemporaryDir folder;
    const QString setup = QStringLiteral("import os, subprocess\nfolder = r'%1/'\np=bl.new_part()\np.box(4,5,6)")
                              .arg(folder.path());
    python::WritePolicy policy;
    int prompts = 0;
    auto answer = python::Permission::Deny;
    policy.ask = [&](const QString& what) {
        EXPECT_FALSE(what.isEmpty());
        ++prompts;
        return answer;
    };
    const auto guarded = [&](QString code) {
        python::WriteCheck scope(policy);
        return backend.python(code);
    };
    ASSERT_FALSE(guarded(setup).error);
    const QString write = "open(folder+'a','w').close()";
    const QString remove = "os.remove(folder+'a')";
    const QString launch = "try:\n subprocess.Popen([folder+'absent'])\nexcept FileNotFoundError: pass";
    const QString save = "p.save(folder+'p.blpart')";
    const QString exportPart = "p.export(folder+'p.step')";
    const QString exportTable = "p.export_configurations(folder+'p.csv')";
    for (const auto& code : {write, remove, launch, save, exportPart, exportTable}) {
        if (code == remove) {
            const int before = prompts;
            ASSERT_FALSE(guarded("open(folder+'a','r').close()").error);
            EXPECT_EQ(prompts, before);
        }
        policy.allowed = false;
        answer = python::Permission::Deny;
        const auto refused = guarded(code);
        EXPECT_TRUE(refused.error) << code.toStdString();
        EXPECT_TRUE(refused.text.contains("user said no")) << refused.text.toStdString();
        answer = python::Permission::Once;
        const int before = prompts;
        const auto reply = guarded(code);
        EXPECT_FALSE(reply.error) << reply.text.toStdString();
        EXPECT_GT(prompts, before);
    }
    answer = python::Permission::Conversation;
    const int before = prompts;
    for (const auto& code : {write, remove, launch, save, exportPart, exportTable}) EXPECT_FALSE(guarded(code).error);
    EXPECT_EQ(prompts, before + 1);
    policy.allowed = false;
    answer = python::Permission::Deny;
    const auto script = QStringList{setup, write, remove, launch, save, exportPart, exportTable}.join('\n');
    EXPECT_FALSE(backend.python(script).error);
    EXPECT_EQ(python::Interpreter::instance().runText("import brokenliquid as bl\n" + script), 0);
    EXPECT_EQ(prompts, before + 1);
}

} // namespace
} // namespace bl::assistant
