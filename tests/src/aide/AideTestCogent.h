/*
 * AideTestCogent.h - the relay and a cogent for LMMS's own tests, in this process
 *
 * Copyright (c) 2026 Softmax, Inc.
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#ifndef LMMS_AIDE_TEST_COGENT_H
#define LMMS_AIDE_TEST_COGENT_H

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>
#include <QWebSocket>
#include <QWebSocketServer>
#include <QtTest>

namespace lmms
{

/*! The relay and a cogent, as much of them as LMMS's own tests need: a
 *  WebSocket server on a loopback port that binds the app that connects,
 *  answers what the AIDE SDK asks of a cogent, and lets a test act, pull and
 *  subscribe as a cogent does. So a test sees what a cogent would see, over
 *  the SDK's real connection, and needs nothing but this process.
 *
 *  It is not a test of the protocol. The SDK's own peer is that, and
 *  tests/aide/scripted-cogent.mjs runs a whole LMMS against it.
 *
 *  Make it before the surface: it names itself in the environment the SDK
 *  reads, so nothing of the user's is used and nothing is asked of Softmax.
 */
class AideTestCogent : public QObject
{
public:
	AideTestCogent() :
		m_server("cogent", QWebSocketServer::NonSecureMode)
	{
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0)
		m_server.setSupportedSubprotocols({"aide.2"});
#endif
		m_server.listen(QHostAddress::LocalHost);
		qputenv("AIDE_RELAY_URL", QString("http://127.0.0.1:%1").arg(m_server.serverPort()).toUtf8());
		qputenv("AIDE_WORKSPACE_ID", "ws_test");
		qputenv("SOFTMAX_TOKEN", "test-credential");
		connect(&m_server, &QWebSocketServer::newConnection, this, [this] {
			m_socket = m_server.nextPendingConnection();
			m_bound = false;
			connect(m_socket, &QWebSocket::textMessageReceived, this, &AideTestCogent::received);
		});
	}

	//! True once the app has registered: its `hello` is in `hello()`.
	bool greeted() { return QTest::qWaitFor([this] { return !m_hello.isEmpty(); }, 15000); }
	const QJsonObject& hello() const { return m_hello; }
	//! The path of the socket and its first frame, as the app sent them.
	QString path() const { return m_socket ? m_socket->requestUrl().path() : QString(); }
	const QJsonObject& firstFrame() const { return m_first; }

	//! The names the app registered, as `sensors` or `actuators`.
	QStringList registered(const QString& kind) const
	{
		QStringList names;
		for (const auto& each : m_hello.value(kind).toArray()) { names.append(each.toObject().value("name").toString()); }
		return names;
	}
	QJsonObject registration(const QString& kind, const QString& name) const
	{
		for (const auto& each : m_hello.value(kind).toArray())
		{
			if (each.toObject().value("name").toString() == name) { return each.toObject(); }
		}
		return {};
	}

	//! Sends a request and returns its id, without waiting for the answer.
	QString post(const QString& method, const QJsonObject& params)
	{
		const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
		send({{"jsonrpc", "2.0"}, {"id", id}, {"method", method}, {"params", params}});
		return id;
	}
	//! The app's answer to a request: a frame with `result` or `error`. Empty when none came.
	QJsonObject answer(const QString& id, int ms = 30000)
	{
		QTest::qWaitFor([this, &id] { return m_answers.contains(id); }, ms);
		return m_answers.take(id);
	}
	QJsonObject request(const QString& method, const QJsonObject& params) { return answer(post(method, params)); }
	QJsonObject act(const QString& actuator, const QJsonObject& args) { return request("act", {{"actuator", actuator}, {"args", args}}); }
	QJsonObject pull(const QString& sensor, const QJsonObject& args = {}) { return request("pull", {{"sensor", sensor}, {"args", args}}); }
	QJsonObject subscribe(const QString& sensor) { return request("subscribe", {{"sensor", sensor}}); }
	QJsonObject unsubscribe(const QString& sensor) { return request("unsubscribe", {{"sensor", sensor}}); }

	//! Why an answer refuses, and with which kind. Empty for one that does not.
	static QString kindOf(const QJsonObject& answer) { return answer.value("error").toObject().value("data").toObject().value("code").toString(); }
	static QString whyOf(const QJsonObject& answer) { return answer.value("error").toObject().value("message").toString(); }

	//! Every push of a sensor so far, as the `params` of its `sense`, oldest first.
	QList<QJsonObject> senses(const QString& sensor) const { return m_senses.value(sensor); }
	//! The newest reading pushed of a state sensor.
	QJsonObject newest(const QString& sensor) const
	{
		const QList<QJsonObject> pushed = m_senses.value(sensor);
		return pushed.isEmpty() ? QJsonObject() : pushed.last().value("value").toObject();
	}
	//! Every event pushed of an events sensor so far, in order.
	QJsonArray events(const QString& sensor) const
	{
		QJsonArray all;
		for (const QJsonObject& push : m_senses.value(sensor))
		{
			for (const auto& event : push.value("events").toArray()) { all.append(event); }
		}
		return all;
	}

	//! The thread as the cogent has it.
	const QJsonArray& messages() const { return m_messages; }
	//! What the user had in front of them at each message they sent, as the app said it.
	const QList<QJsonObject>& contexts() const { return m_contexts; }
	//! The cogent says something in the chat; with `asks`, a question.
	void say(const QString& text, bool asks = false)
	{
		QJsonObject message{{"seq", m_messages.size() + 1}, {"role", "cogent"}, {"text", text}, {"at", "2026-12-04T19:02:11Z"}};
		if (asks) { message.insert("asks", true); }
		m_messages.append(message);
		notify("chat.message", {{"thread", Thread}, {"message", message}});
	}
	//! A notification. Every frame has an id of its own; the method, not the id, says that it is one.
	void notify(const QString& method, const QJsonObject& params)
	{
		send({{"jsonrpc", "2.0"}, {"id", QUuid::createUuid().toString(QUuid::WithoutBraces)}, {"method", method},
			{"params", params}});
	}

private:
	static constexpr const char* Thread = "thread_test";

	void send(const QJsonObject& frame)
	{
		if (m_socket) { m_socket->sendTextMessage(QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact))); }
	}

	void received(const QString& text)
	{
		const QJsonObject frame = QJsonDocument::fromJson(text.toUtf8()).object();
		if (!m_bound)
		{
			// The relay's part: the credential is the first frame, then the binding and whether the cogent is there.
			m_first = frame;
			m_bound = true;
			send({{"binding", QJsonObject{{"frontend_id", "frontend_test"}, {"version", "2"}, {"max_message_bytes", 1048576}}}});
			notify("aide.presence", {{"present", true}});
			return;
		}
		const QString method = frame.value("method").toString();
		const QJsonObject params = frame.value("params").toObject();
		if (method.isEmpty())
		{
			m_answers.insert(frame.value("id").toString(), frame);
			return;
		}
		// `sense` is the one notification an app sends. It has an id like every frame, and gets no answer.
		if (method == "sense")
		{
			m_senses[params.value("sensor").toString()].append(params);
			return;
		}
		if (!frame.contains("id")) { return; }
		// The cogent's part: what an app asks of it.
		QJsonObject result;
		if (method == "hello")
		{
			m_hello = params;
			result = {{"chat", QJsonObject{{"thread", Thread}, {"last_seq", m_messages.size()}, {"busy", false}}}};
		}
		else if (method == "chat.history")
		{
			QJsonArray later;
			for (const auto& message : m_messages)
			{
				if (message.toObject().value("seq").toInt() > params.value("after_seq").toInt()) { later.append(message); }
			}
			result = {{"thread", Thread}, {"messages", later}, {"more", false}, {"busy", false}};
		}
		else if (method == "chat.send")
		{
			const QJsonObject message{{"seq", m_messages.size() + 1}, {"role", "user"}, {"text", params.value("text")},
				{"at", "2026-12-04T19:02:11Z"}};
			m_messages.append(message);
			m_contexts.append(params.value("context").toObject());
			send({{"jsonrpc", "2.0"}, {"id", frame.value("id")}, {"result", QJsonObject{{"thread", Thread}, {"seq", message.value("seq")}}}});
			notify("chat.message", {{"thread", Thread}, {"message", message}});
			return;
		}
		else if (method == "chat.cancel") { result = {{"cancelled", false}}; }
		else
		{
			send({{"jsonrpc", "2.0"}, {"id", frame.value("id")}, {"error", QJsonObject{{"code", -32000},
				{"message", "The test cogent does not know " + method}, {"data", QJsonObject{{"code", "unsupported"}}}}}});
			return;
		}
		send({{"jsonrpc", "2.0"}, {"id", frame.value("id")}, {"result", result}});
	}

	QWebSocketServer m_server;
	QWebSocket* m_socket = nullptr;
	bool m_bound = false;
	QJsonObject m_first, m_hello;
	QHash<QString, QJsonObject> m_answers;
	QHash<QString, QList<QJsonObject>> m_senses;
	QJsonArray m_messages;
	QList<QJsonObject> m_contexts;
};

} // namespace lmms

#endif // LMMS_AIDE_TEST_COGENT_H
