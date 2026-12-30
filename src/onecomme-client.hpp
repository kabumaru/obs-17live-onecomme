// わんコメ本体のHTTP APIへ、コメントを1件ずつ順番に送る
#pragma once
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QObject>
#include <QQueue>
#include <QUrl>
#include <QUuid>

#include <functional>

class OneCommeClient : public QObject {
public:
	static constexpr const char *FRAME_NAME = "17LIVE";

	QString baseUrl = "http://localhost:11180";
	QString frameId; // わんコメの「枠」のID。空なら自動で探すか作る
	std::function<void(const QString &)> onFrameFound;  // 枠が決まった(保存用)
	std::function<void(bool, const QString &)> onState; // 送信できているか、とその説明

	explicit OneCommeClient(QObject *parent = nullptr) : QObject(parent)
	{
		network.setProxy(QNetworkProxy::NoProxy);
	}

	void send(const QJsonObject &comment)
	{
		if (queue.size() >= MAX_QUEUE)
			queue.dequeue();
		queue.enqueue(comment);
		pump();
	}

private:
	static constexpr int MAX_QUEUE = 200;

	QNetworkAccessManager network;
	QQueue<QJsonObject> queue;
	bool busy = false;
	bool frameReady = false; // このあいだに枠の存在を確認したか
	bool retried = false;    // 先頭の1件を、枠を探し直して送り直したか

	QNetworkRequest request(const QString &path) const
	{
		QNetworkRequest r(QUrl(baseUrl + path));
		r.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
		r.setTransferTimeout(5000);
		return r;
	}

	void call(QNetworkReply *reply, std::function<void(int, const QByteArray &)> done)
	{
		connect(reply, &QNetworkReply::finished, this, [reply, done] {
			reply->deleteLater();
			// 接続できなかったときは 0
			done(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), reply->readAll());
		});
	}

	static bool ok(int status) { return status >= 200 && status < 300; }

	void state(bool good, const QString &text)
	{
		const auto notify = onState; // 呼び出し先が onState を差し替えてもよいように複製する
		if (notify)
			notify(good, text);
	}

	void pump()
	{
		if (busy || queue.isEmpty())
			return;
		busy = true;
		if (frameReady)
			post();
		else
			findFrame(true);
	}

	// 溜めておくと、後からわんコメを起動したときに古いコメントが一気に流れるため捨てる
	void fail(const QString &text)
	{
		queue.clear();
		busy = false;
		frameReady = false;
		retried = false;
		state(false, text);
	}

	void failStatus(int status)
	{
		if (status == 0)
			fail("わんコメに接続できません。わんコメを起動してください。");
		else
			fail(QString("わんコメがエラーを返しました（HTTP %1）。").arg(status));
	}

	void findFrame(bool mayCreate)
	{
		call(network.get(request("/api/services")), [this, mayCreate](int status, const QByteArray &body) {
			if (!ok(status)) {
				failStatus(status);
				return;
			}
			const QJsonDocument doc = QJsonDocument::fromJson(body);
			const QJsonArray frames = doc.isArray() ? doc.array() : doc.object()["services"].toArray();
			QString byName;
			for (const QJsonValue &value : frames) {
				const QJsonObject frame = value.toObject();
				const QString id = frame["id"].toString();
				if (id.isEmpty())
					continue;
				if (id == frameId) {
					useFrame(id);
					return;
				}
				if (byName.isEmpty() && frame["name"].toString() == FRAME_NAME)
					byName = id;
			}
			if (!byName.isEmpty())
				useFrame(byName);
			else if (mayCreate)
				createFrame();
			else
				fail("わんコメに枠を作れませんでした。わんコメで「17LIVE」という名前の枠を追加してください。");
		});
	}

	void createFrame()
	{
		const QJsonObject frame{
			{"id", QUuid::createUuid().toString(QUuid::WithoutBraces)},
			{"name", FRAME_NAME},
			{"url", ""},
			{"enabled", true},
			{"speech", false}, // 棒読みプラグインと二重に読まないよう、最初はオフ
			{"write", true},
			{"persist", true},
			{"color", QJsonObject{{"r", 255}, {"g", 45}, {"b", 85}}},
		};
		call(network.post(request("/api/services"), QJsonDocument(frame).toJson(QJsonDocument::Compact)),
		     [this](int status, const QByteArray &) {
			     if (status == 0)
				     failStatus(status);
			     else
				     findFrame(false); // 本当にできたかを一覧で確かめる
		     });
	}

	void useFrame(const QString &id)
	{
		if (frameId != id) {
			frameId = id;
			if (onFrameFound)
				onFrameFound(id);
		}
		frameReady = true;
		post();
	}

	void post()
	{
		const QJsonObject body{{"service", QJsonObject{{"id", frameId}}}, {"comment", queue.head()}};
		call(network.post(request("/api/comments"), QJsonDocument(body).toJson(QJsonDocument::Compact)),
		     [this](int status, const QByteArray &) {
			     if (status == 0) {
				     failStatus(status);
				     return;
			     }
			     if (!ok(status) && !retried) {
				     // 枠が消された可能性があるので、探し直して1回だけ送り直す
				     retried = true;
				     findFrame(true);
				     return;
			     }
			     if (!ok(status)) {
				     failStatus(status);
				     return;
			     }
			     retried = false;
			     queue.dequeue();
			     busy = false;
			     state(true, "わんコメへ送信できています。");
			     pump();
		     });
	}
};
