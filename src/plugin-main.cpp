// 17LIVEのコメントをわんコメへ流すアドオン。棒読み・弾幕プラグインとは独立したDLLとして動く
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <plugin-support.h>

#include <QAction>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDockWidget>
#include <QFormLayout>
#include <QGridLayout>
#include <QLabel>
#include <QMainWindow>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTimer>
#include <QVBoxLayout>

#include <iterator>
#include <string>

#include "comment-builder.hpp"
#include "onecomme-client.hpp"
#include "push-server.hpp"
#include "qcef-widget.hpp"
#include "watcher-js.h"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

static const char *TITLE = "17LIVE わんコメ連携";

struct Kind {
	const char *key;
	const char *label;
	bool on;
};

struct Config {
	bool enabled = true;
	bool giftPrice = true;
	int port = 52118;
	int oneCommePort = 11180;
	Kind kinds[7] = {
		{"comment", "コメント", true}, {"gift", "ギフト", true},  {"yell", "エール", true},
		{"poke", "Poke", false},       {"like", "いいね", false}, {"join", "参加", false},
		{"share", "シェア", false},
	};
};

static Config cfg;
static QPointer<PushServer> server;
static QPointer<OneCommeClient> client;
static QPointer<QTimer> timer;
static bool lastGood = true; // 同じ失敗を何度もログに書かないため

static QSettings settings()
{
	return QSettings("obs-17live-onecomme", "settings");
}

static void loadConfig()
{
	auto s = settings();
	cfg.enabled = s.value("enabled", cfg.enabled).toBool();
	cfg.giftPrice = s.value("giftPrice", cfg.giftPrice).toBool();
	cfg.port = qBound(1024, s.value("port", cfg.port).toInt(), 65535);
	cfg.oneCommePort = qBound(1, s.value("oneCommePort", cfg.oneCommePort).toInt(), 65535);
	for (Kind &kind : cfg.kinds)
		kind.on = s.value(QString("kind_") + kind.key, kind.on).toBool();
}

static void saveConfig()
{
	auto s = settings();
	s.setValue("enabled", cfg.enabled);
	s.setValue("giftPrice", cfg.giftPrice);
	s.setValue("port", cfg.port);
	s.setValue("oneCommePort", cfg.oneCommePort);
	for (const Kind &kind : cfg.kinds)
		s.setValue(QString("kind_") + kind.key, kind.on);
}

static void applyClient()
{
	client->baseUrl = QString("http://localhost:%1").arg(cfg.oneCommePort);
}

static void onPush(const QJsonObject &message)
{
	if (!cfg.enabled || message["text"].toString().isEmpty())
		return;
	const QString kind = message["kind"].toString();
	for (const Kind &k : cfg.kinds)
		if (k.on && kind == k.key)
			client->send(buildComment(message, cfg.giftPrice));
}

static QMainWindow *mainWindow()
{
	return static_cast<QMainWindow *>(obs_frontend_get_main_window());
}

static QCefWidget *chatWidget()
{
	auto *main = mainWindow();
	if (!main)
		return nullptr;
	auto *dock = main->findChild<QDockWidget *>("OneSevenLiveChatDock");
	QWidget *w = dock ? dock->widget() : nullptr;
	return (w && w->inherits("QCefWidget")) ? static_cast<QCefWidget *>(w) : nullptr;
}

static void replace(std::string &s, const std::string &from, const std::string &to)
{
	const auto pos = s.find(from);
	if (pos != std::string::npos)
		s.replace(pos, from.size(), to);
}

// 何度実行しても安全。ページ再読み込みやドック再作成に追従するため定期的に呼ぶ
static void inject()
{
	QCefWidget *w = chatWidget();
	if (!w || !server || !server->isListening())
		return;
	std::string js = WATCHER_JS;
	replace(js, "__PORT__", std::to_string(cfg.port));
	replace(js, "__TOKEN__", server->token().toStdString());
	w->executeJavaScript(js);
}

static bool startServer()
{
	if (server->listen(static_cast<quint16>(cfg.port)))
		return true;
	obs_log(LOG_WARNING, "cannot listen on port %d", cfg.port);
	return false;
}

static void warnPort()
{
	QMessageBox::warning(
		mainWindow(), TITLE,
		QString("ポート %1 が他のソフトに使われています。設定で別の番号に変えてください。").arg(cfg.port));
}

static void logState(bool good, const QString &text)
{
	if (good != lastGood)
		obs_log(good ? LOG_INFO : LOG_WARNING, "%s", text.toUtf8().constData());
	lastGood = good;
}

// テスト用のコメントとギフトを送り、結果を画面に出す
static void sendTest()
{
	client->onState = [](bool good, const QString &text) {
		client->onState = logState;
		logState(good, text);
		QTimer::singleShot(0, client.data(), [good, text] {
			if (!good) {
				QMessageBox::warning(mainWindow(), TITLE, text);
				return;
			}
			QString message = "わんコメの「17LIVE」の枠にテストコメントを送りました。";
			if (!server->isListening())
				message +=
					QString("\n\nただし、ポート %1 が使えないため、17LIVEのコメントを受け取れません。設定で番号を変えてください。")
						.arg(cfg.port);
			else if (!chatWidget())
				message +=
					"\n\n17LIVEのコメント画面がまだ開かれていません。配信中は開いたままにしてください。";
			QMessageBox::information(mainWindow(), TITLE, message);
		});
	};
	const QJsonObject user{{"userId", "17live-test"}, {"name", "テストさん"}};
	QJsonObject comment = user;
	comment["kind"] = "comment";
	comment["text"] = "17LIVEからのテストコメントです";
	client->send(buildComment(comment, cfg.giftPrice));
	QJsonObject gift = user;
	gift["kind"] = "gift";
	gift["text"] = "テストギフト ×3";
	gift["giftId"] = "test";
	gift["giftName"] = "テストギフト";
	gift["giftCount"] = 3;
	gift["coins"] = 30;
	client->send(buildComment(gift, cfg.giftPrice));
}

static QSpinBox *spinBox(int low, int value, int high)
{
	auto *spin = new QSpinBox;
	spin->setRange(low, high);
	spin->setValue(value);
	return spin;
}

static void editSettings()
{
	QDialog dialog(mainWindow());
	dialog.setWindowTitle(QString(TITLE) + ": 設定");

	auto *kindGrid = new QGridLayout;
	QCheckBox *kindBoxes[std::size(cfg.kinds)];
	for (int i = 0; i < static_cast<int>(std::size(cfg.kinds)); i++) {
		kindBoxes[i] = new QCheckBox(cfg.kinds[i].label);
		kindBoxes[i]->setChecked(cfg.kinds[i].on);
		kindGrid->addWidget(kindBoxes[i], i / 4, i % 4);
	}
	auto *giftPrice = new QCheckBox("ギフトのコイン数を「金額」として渡す（円ではありません）");
	giftPrice->setChecked(cfg.giftPrice);
	auto *oneCommePort = spinBox(1, cfg.oneCommePort, 65535);
	auto *port = spinBox(1024, cfg.port, 65535);

	auto *form = new QFormLayout;
	form->addRow("わんコメへ送るもの", kindGrid);
	form->addRow("", giftPrice);
	form->addRow("わんコメのポート（通常 11180）", oneCommePort);
	form->addRow("受け取り用ポート", port);

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
	QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
	auto *layout = new QVBoxLayout(&dialog);
	layout->addLayout(form);
	layout->addWidget(buttons);
	if (dialog.exec() != QDialog::Accepted)
		return;

	for (size_t i = 0; i < std::size(cfg.kinds); i++)
		cfg.kinds[i].on = kindBoxes[i]->isChecked();
	cfg.giftPrice = giftPrice->isChecked();
	cfg.oneCommePort = oneCommePort->value();
	applyClient();
	const int oldPort = cfg.port;
	cfg.port = port->value();
	if (cfg.port != oldPort || !server->isListening()) {
		if (startServer()) {
			inject();
		} else {
			warnPort();
			cfg.port = oldPort;
			startServer();
		}
	}
	saveConfig();
}

static void onEvent(enum obs_frontend_event event, void *)
{
	if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING && !timer) {
		timer = new QTimer(mainWindow());
		QObject::connect(timer.data(), &QTimer::timeout, inject);
		timer->start(2000);
	} else if (event == OBS_FRONTEND_EVENT_EXIT) {
		delete timer.data();
		if (server)
			server->stop();
		delete client.data();
	}
}

static QAction *addMenu(const char *label)
{
	return static_cast<QAction *>(obs_frontend_add_tools_menu_qaction(label));
}

bool obs_module_load(void)
{
	loadConfig();
	client = new OneCommeClient;
	client->frameId = settings().value("frameId").toString();
	client->onFrameFound = [](const QString &id) {
		settings().setValue("frameId", id);
	};
	client->onState = logState;
	applyClient();
	server = new PushServer;
	server->onPush = [](const QJsonObject &message) {
		if (client)
			onPush(message);
	};
	startServer();

	auto *enable = addMenu("17LIVE わんコメ連携: 送信する");
	enable->setCheckable(true);
	enable->setChecked(cfg.enabled);
	QObject::connect(enable, &QAction::toggled, server.data(), [](bool on) {
		cfg.enabled = on;
		saveConfig();
	});
	QObject::connect(addMenu("17LIVE わんコメ連携: 設定..."), &QAction::triggered, server.data(), editSettings);
	QObject::connect(addMenu("17LIVE わんコメ連携: テスト送信"), &QAction::triggered, server.data(), sendTest);

	obs_frontend_add_event_callback(onEvent, nullptr);
	obs_log(LOG_INFO, "loaded (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_unload(void)
{
	obs_frontend_remove_event_callback(onEvent, nullptr);
	delete client.data();
	delete server.data();
}
