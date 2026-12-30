// 17LIVEの出来事を、わんコメのコメント形式に変換する
#pragma once
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QUuid>

// わんコメのテンプレートはコメントをHTMLとして表示することがあるため、タグとして働かないようにする
inline QString safeText(QString text)
{
	return text.replace('<', QStringLiteral("＜"));
}

inline QJsonObject buildComment(const QJsonObject &message, bool giftPrice)
{
	const QString kind = message["kind"].toString();
	const QString name = safeText(message["name"].toString());
	const QString userId = message["userId"].toString();
	const QString picture = message["picture"].toString();
	const QString text = safeText(message["text"].toString());
	const QString time = message["time"].toString();
	const bool gift = kind == "gift";

	QJsonObject comment{
		{"id", "17live-" + QUuid::createUuid().toString(QUuid::WithoutBraces)},
		{"liveId", "17live"},
		{"userId", !userId.isEmpty() ? userId : "17live-" + (name.isEmpty() ? QString("unknown") : name)},
		{"name", name.isEmpty() ? QString("17LIVE") : name},
		{"displayName", name.isEmpty() ? QString("17LIVE") : name},
		{"profileImage", picture},
		{"originalProfileImage", picture},
		{"badges", QJsonArray()},
		{"isOwner", message["isStreamer"].toBool()},
		{"hasGift", gift},
		{"comment", text},
		{"speechText", text},
		{"timestamp", time.isEmpty() ? QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs) : time},
		{"meta", QJsonObject{{"platform", "17live"}, {"kind", kind}}},
	};
	if (gift) {
		const double coins = message["coins"].toDouble();
		const QString giftName = safeText(message["giftName"].toString());
		comment["giftName"] = giftName;
		comment["giftCount"] = message["giftCount"].toInt(1);
		comment["giftData"] = QJsonObject{{"id", message["giftId"].toString()},
						  {"name", giftName},
						  {"count", message["giftCount"].toInt(1)},
						  {"coins", coins}};
		if (giftPrice && coins > 0) {
			comment["price"] = coins;
			comment["unit"] = "コイン";
			comment["paidText"] = QString::number(coins, 'f', 0) + "コイン";
		}
	}
	return comment;
}
