// PC内だけで動く小さなHTTPサーバー。コメントドックからコメントを受け取る
#pragma once
#include <QByteArray>
#include <QHash>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkProxy>
#include <QObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>

#include <functional>

class PushServer : public QObject {
public:
	std::function<void(const QJsonObject &)> onPush;

	explicit PushServer(QObject *parent = nullptr) : QObject(parent)
	{
		for (QTcpServer *s : {&v4, &v6}) {
			s->setProxy(QNetworkProxy::NoProxy);
			connect(s, &QTcpServer::newConnection, this, [this, s] {
				while (QTcpSocket *socket = s->nextPendingConnection())
					accept(socket);
			});
		}
	}

	~PushServer() override
	{
		for (QTcpServer *s : {&v4, &v6})
			for (QTcpSocket *socket : s->findChildren<QTcpSocket *>())
				socket->disconnect(this);
	}

	void stop()
	{
		v4.close();
		v6.close();
	}

	bool listen(quint16 port)
	{
		stop();
		if (!v4.listen(QHostAddress::LocalHost, port))
			return false;
		v6.listen(QHostAddress::LocalHostIPv6, port); // IPv6が無効なPCでは失敗してよい
		return true;
	}

	bool isListening() const { return v4.isListening(); }
	QByteArray token() const { return secret; }

private:
	static constexpr int MAX_REQUEST = 32 * 1024;

	QTcpServer v4, v6;
	QHash<QTcpSocket *, QByteArray> buffers;
	const QByteArray secret = QUuid::createUuid().toByteArray(QUuid::Id128);

	void accept(QTcpSocket *socket)
	{
		connect(socket, &QTcpSocket::readyRead, this, [this, socket] { read(socket); });
		connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
			buffers.remove(socket);
			socket->deleteLater();
		});
		// 要求を送ってこない接続は閉じる
		QTimer::singleShot(10000, socket, [socket] { socket->abort(); });
	}

	static void reply(QTcpSocket *socket, const char *status)
	{
		socket->write(QByteArray("HTTP/1.1 ") + status + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
		socket->disconnectFromHost();
	}

	void read(QTcpSocket *socket)
	{
		QByteArray &buffer = buffers[socket];
		buffer += socket->readAll();
		if (buffer.size() > MAX_REQUEST) {
			buffer.clear();
			reply(socket, "413 Payload Too Large");
			return;
		}
		const auto end = buffer.indexOf("\r\n\r\n");
		if (end < 0)
			return;

		const QList<QByteArray> lines = buffer.left(end).split('\n');
		const QList<QByteArray> request = lines.first().trimmed().split(' ');
		qsizetype length = 0;
		for (const QByteArray &line : lines) {
			const auto colon = line.indexOf(':');
			if (line.left(colon).trimmed().toLower() == "content-length")
				length = line.mid(colon + 1).trimmed().toLongLong();
		}
		if (request.size() < 2 || length < 0 || length > MAX_REQUEST) {
			buffer.clear();
			reply(socket, "400 Bad Request");
			return;
		}
		if (buffer.size() < end + 4 + length)
			return;
		const QByteArray body = buffer.mid(end + 4, length);
		buffer.clear();

		// 合言葉を知っているのは、このプラグインが注入したスクリプトだけ
		if (request[0] != "POST" || request[1] != "/push?token=" + secret) {
			reply(socket, "404 Not Found");
			return;
		}
		reply(socket, "204 No Content");
		const QJsonDocument doc = QJsonDocument::fromJson(body);
		if (doc.isObject() && onPush)
			onPush(doc.object());
	}
};
