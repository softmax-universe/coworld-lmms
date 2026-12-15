/*
 * AideSessionTest.cpp - the session, as a guest, an owner and a cogent see it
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

#include <QTemporaryDir>
#include <QWebSocket>
#include <QWebSocketServer>
#include <QtTest>

#include "AideSession.h"
#include "AideSessionRelay.h"
#include "AideSurface.h"
#include "AideTestCogent.h"
#include <QDomDocument>
#include "InstrumentTrack.h"
#include "Instrument.h"
#include "MidiClip.h"
#include "Note.h"
#include "Engine.h"
#include "NotePlayHandle.h"
#include "ProjectJournal.h"
#include "Song.h"

using namespace lmms;

namespace
{

QString packed(const QString& xml) { return QString::fromLatin1(qCompress(xml.toUtf8()).toBase64()); }
QString unpacked(const QJsonValue& base64) { return QString::fromUtf8(qUncompress(QByteArray::fromBase64(base64.toString().toLatin1()))); }

// The same project at another tempo.
QString atTempo(QString xml, int tempo)
{
	return xml.replace(QRegularExpression(R"lit(bpm="\d+")lit"), QString("bpm=\"%1\"").arg(tempo));
}

// The other end of a session's socket, as a test holds it: every frame that came, and a way to wait for one.
struct Peer
{
	QWebSocket* socket = nullptr;
	QList<QJsonObject> frames;

	void hold(QWebSocket* held)
	{
		socket = held;
		QObject::connect(socket, &QWebSocket::textMessageReceived, socket,
			[this](const QString& text) { frames.append(QJsonDocument::fromJson(text.toUtf8()).object()); });
	}
	void send(const QJsonObject& frame) { socket->sendTextMessage(QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact))); }
	//! The next frame of this type, taken out of what came. Empty when none comes.
	QJsonObject next(const QString& type, int ms = 10000)
	{
		QJsonObject found;
		QTest::qWaitFor([&] {
			for (qsizetype index = 0; index < frames.size(); ++index)
			{
				if (frames.at(index).value("type").toString() == type)
				{
					found = frames.takeAt(index);
					return true;
				}
			}
			return false;
		}, ms);
		return found;
	}
};

} // namespace

// LMMS's engine with its session and its surface. The cogent lives in this
// test (AideTestCogent.h), and so does the other end of the session: a
// socket that joins as a guest's LMMS would, and a server that a session
// here joins as it would an owner's. What goes over the socket is what
// doc/aide-session.md says. tests/aide/session-pair.py has three whole
// copies of LMMS in one session.
class AideSessionTest : public QObject
{
	Q_OBJECT
private:
	AideTestCogent* m_cogent = nullptr;
	AideSurface* m_surface = nullptr;
	AideSession* m_session = nullptr;
	QTemporaryDir m_folder;

	static int tempo() { return Engine::getSong()->getTempo(); }
	// The user sets the tempo, as the tempo box does: a checkpoint, then the value.
	static void userSetsTempo(int tempo)
	{
		Engine::getSong()->tempoModel().addJournalCheckPoint();
		Engine::getSong()->tempoModel().setValue(tempo);
	}
	QJsonObject actuate(const QString& actuator, const QJsonObject& args) { return m_cogent->act(actuator, args); }
	QJsonObject pulled(const QString& sensor, const QJsonObject& args = {})
	{
		return m_cogent->pull(sensor, args).value("result").toObject().value("value").toObject();
	}

private slots:
	void initTestCase()
	{
		QVERIFY(m_folder.isValid());
		qputenv("LMMS_SESSION_DIR", m_folder.filePath("sessions").toUtf8());
		qputenv("LMMS_SESSION_NAME", "Ana");
		qputenv("LMMS_SESSION_PORT", "0");
		qputenv("LMMS_SESSION_HOST", "127.0.0.1");
		m_cogent = new AideTestCogent;
		NotePlayHandleManager::init();
		Engine::init(true);
		Engine::getSong()->createNewProject();
		Engine::projectJournal()->setJournalling(true);
		m_surface = new AideSurface(this);
		m_session = new AideSession(m_surface);
		registerAideSensors(*m_surface);
		registerAideActuators(*m_surface);
		registerAideSession(*m_surface, *m_session);
		m_surface->start();
		QVERIFY(m_cogent->greeted());
		QVERIFY(m_cogent->subscribe("session").contains("result"));
		QVERIFY(m_cogent->subscribe("session_chat").contains("result"));
	}

	void cleanupTestCase()
	{
		delete m_surface;
		delete m_cogent;
		Engine::destroy();
		NotePlayHandleManager::free();
	}

	void aSessionIsPrivateUntilItIsMadePublic()
	{
		QCOMPARE(m_cogent->registered("sensors").mid(m_cogent->registered("sensors").size() - 3),
			(QStringList{"session", "session_chat", "project_file"}));
		QCOMPARE(m_cogent->registered("actuators").mid(m_cogent->registered("actuators").size() - 3),
			(QStringList{"session_say", "session_restore", "load_project_file"}));
		QTRY_COMPARE(m_cogent->newest("session"), (QJsonObject{{"mode", "private"}, {"you", "Ana"}}));
		QCOMPARE(m_session->members().size(), 0);
		// Nobody to say it to.
		QCOMPARE(AideTestCogent::kindOf(actuate("session_say", {{"text", "Anyone?"}})), QString("failed"));
		QVERIFY(!m_session->say("Anyone?"));
	}

	void theCogentKeepsTheProjectAsAFileAndGivesOneBack()
	{
		userSetsTempo(97);
		const QJsonObject file = pulled("project_file");
		QCOMPARE(file.value("name").toString(), QString("untitled.mmpz"));
		const QByteArray bytes = QByteArray::fromBase64(file.value("base64").toString().toLatin1());
		QCOMPARE(file.value("bytes").toInt(), int(bytes.size()));
		// What an .mmpz file is: the XML, compressed as Qt does it.
		const QString xml = QString::fromUtf8(qUncompress(bytes));
		QVERIFY(xml.contains("<lmms-project") && xml.contains("bpm=\"97\""));
		const QJsonObject text = pulled("project_file", {{"format", "mmp"}});
		QCOMPARE(text.value("name").toString(), QString("untitled.mmp"));
		QCOMPARE(text.value("xml").toString(), xml);
		QCOMPARE(AideTestCogent::kindOf(m_cogent->pull("project_file", {{"format", "wav"}})), QString("invalid"));

		// Given back at another tempo. The user's unsaved work is theirs to lose.
		QVERIFY(Engine::getSong()->isModified());
		QCOMPARE(AideTestCogent::kindOf(actuate("load_project_file", {{"xml", atTempo(xml, 81)}})), QString("forbidden"));
		QCOMPARE(tempo(), 97);
		QVERIFY(actuate("load_project_file", {{"xml", atTempo(xml, 81)}, {"discard_changes", true}}).contains("result"));
		QCOMPARE(tempo(), 81);
		QVERIFY(actuate("load_project_file", {{"base64", packed(atTempo(xml, 83))}, {"discard_changes", true}}).contains("result"));
		QCOMPARE(tempo(), 83);
		QCOMPARE(AideTestCogent::kindOf(actuate("load_project_file", {{"xml", "<html/>"}, {"discard_changes", true}})), QString("invalid"));
		QCOMPARE(AideTestCogent::kindOf(actuate("load_project_file", {})), QString("invalid"));
		QCOMPARE(tempo(), 83);
	}

	void anOwnerAndAGuest()
	{
		// Publishing saves the project where it is, and goes on with a copy.
		const QString own = m_folder.filePath("mine.mmpz");
		QVERIFY(Engine::getSong()->guiSaveProjectAs(own));
		userSetsTempo(100);
		QString why;
		QVERIFY2(m_session->publish("Jam", &why), qPrintable(why));
		QCOMPARE(m_session->mode(), AideSession::Mode::Public);
		const QString fork = Engine::getSong()->projectFileName();
		QVERIFY2(fork.startsWith(m_folder.filePath("sessions")) && QFileInfo::exists(fork), qPrintable(fork));
		{
			// The user's own file has the song as it was when they published.
			QFile saved(own);
			QVERIFY(saved.open(QIODevice::ReadOnly));
			QVERIFY(QString::fromUtf8(qUncompress(saved.readAll())).contains("bpm=\"100\""));
		}
		QVERIFY(!m_session->publish("Again", &why));
		QTRY_COMPARE(m_cogent->newest("session").value("mode").toString(), QString("public"));
		QCOMPARE(m_cogent->newest("session").value("address").toString(), m_session->address());
		QCOMPARE(m_cogent->newest("session").value("revision").toInt(), 1);

		// A guest's LMMS joins: it is given the song, the members and the chat.
		Peer guest;
		QWebSocket socket;
		guest.hold(&socket);
		socket.open(QUrl(m_session->address()));
		QTRY_COMPARE(socket.state(), QAbstractSocket::ConnectedState);
		// Nothing is told to one that has not said who it is.
		guest.send({{"type", "say"}, {"text", "Let me in"}});
		guest.send({{"type", "join"}, {"name", "  Ben  "}});
		const QJsonObject welcome = guest.next("welcome");
		QCOMPARE(welcome.value("rev").toInt(), 1);
		QCOMPARE(welcome.value("session").toObject().value("title").toString(), QString("Jam"));
		QCOMPARE(welcome.value("session").toObject().value("owner").toString(), QString("Ana"));
		QCOMPARE(welcome.value("chat").toArray().size(), 0);
		const QString song = unpacked(welcome.value("project"));
		QVERIFY(song.contains("bpm=\"100\""));
		// The song travels without the places of anyone's windows.
		QVERIFY(!QRegularExpression(R"(<trackcontainer[^>]*\bvisible=)").match(song).hasMatch());
		const QString me = welcome.value("you").toString();
		QCOMPARE(guest.next("members").value("members").toArray().size(), 2);
		QTRY_COMPARE(m_cogent->newest("session").value("members").toArray().size(), 2);
		QCOMPARE(guest.next("chat").value("message").toObject().value("text").toString(), QString("Ben joined."));

		// What the owner changes, everyone gets.
		userSetsTempo(111);
		const QJsonObject second = guest.next("state");
		QCOMPARE(second.value("rev").toInt(), 2);
		QCOMPARE(second.value("by").toString(), QString("Ana"));
		QVERIFY(unpacked(second.value("project")).contains("bpm=\"111\""));
		// And so what the owner's cogent changes.
		QVERIFY(actuate("load_project_file", {{"xml", atTempo(song, 112)}}).contains("result"));
		const QJsonObject third = guest.next("state");
		QCOMPARE(third.value("rev").toInt(), 3);
		QVERIFY(unpacked(third.value("project")).contains("bpm=\"112\""));

		// What a guest proposes from the current revision is loaded here.
		guest.send({{"type", "propose"}, {"base", 3}, {"project", packed(atTempo(song, 122))}});
		QCOMPARE(guest.next("accepted").value("rev").toInt(), 4);
		QCOMPARE(tempo(), 122);
		QTRY_COMPARE(m_cogent->newest("session").value("changed_by").toString(), QString("Ben"));
		QCOMPARE(Engine::getSong()->projectFileName(), fork);
		// From an older one it is refused, and the guest is sent the song as it is.
		guest.send({{"type", "propose"}, {"base", 3}, {"project", packed(atTempo(song, 133))}});
		const QJsonObject refused = guest.next("rejected");
		QCOMPARE(refused.value("rev").toInt(), 4);
		QVERIFY(unpacked(refused.value("project")).contains("bpm=\"122\""));
		QCOMPARE(tempo(), 122);
		// What is no project is refused too, and nothing is loaded.
		guest.send({{"type", "propose"}, {"base", 4}, {"project", packed("<html/>")}});
		QCOMPARE(guest.next("rejected").value("rev").toInt(), 4);
		QCOMPARE(tempo(), 122);

		// When both change the song at once, the owner's change stands.
		userSetsTempo(90);
		guest.send({{"type", "propose"}, {"base", 4}, {"project", packed(atTempo(song, 95))}});
		const QJsonObject owners = guest.next("state");
		QCOMPARE(owners.value("rev").toInt(), 5);
		QVERIFY(unpacked(owners.value("project")).contains("bpm=\"90\""));
		QCOMPARE(guest.next("rejected").value("rev").toInt(), 5);
		QCOMPARE(tempo(), 90);

		// A session at rest stays at its revision.
		QTest::qWait(7000);
		QCOMPARE(m_session->revision(), 5);
		QVERIFY(guest.next("state", 100).isEmpty());

		// Each is a version: the owner's two changes in a row are one. The cogent goes back to one for its user.
		const QJsonArray versions = m_cogent->newest("session").value("versions").toArray();
		QStringList kept;
		for (const auto& each : versions)
		{
			const QJsonObject version = each.toObject();
			QStringList what;
			for (const auto& one : version.value("what").toArray()) { what.append(one.toString()); }
			kept.append(QString("%1 %2 %3").arg(version.value("revision").toInt()).arg(version.value("by").toString(), what.join("; ")));
		}
		QCOMPARE(kept, (QStringList{"1 Ana ", "3 Ana tempo 100 → 112", "4 Ben tempo 112 → 122", "5 Ana tempo 122 → 90"}));
		QCOMPARE(QDir(m_session->versionsFolder()).entryList(QDir::Files),
			(QStringList{"0001 Ana.mmpz", "0003 Ana.mmpz", "0004 Ben.mmpz", "0005 Ana.mmpz"}));
		QCOMPARE(AideTestCogent::kindOf(actuate("session_restore", {{"revision", 2}})), QString("failed"));
		QVERIFY(actuate("session_restore", {{"revision", 4}}).contains("result"));
		QCOMPARE(tempo(), 122);
		const QJsonObject back = guest.next("state");
		QCOMPARE(back.value("rev").toInt(), 6);
		QVERIFY(unpacked(back.value("project")).contains("bpm=\"122\""));
		QVERIFY(guest.next("chat").value("message").toObject().value("text").toString().contains("went back to version 4"));
		QVERIFY(m_session->restoreVersion(5));
		QCOMPARE(tempo(), 90);
		QCOMPARE(guest.next("state").value("rev").toInt(), 7);
		QVERIFY(!guest.next("chat").isEmpty());

		// The owner is asked first. A later proposal takes the place of the one that waits, and each answer names
		// the proposal it is to.
		m_session->setReview(true);
		guest.send({{"type", "propose"}, {"n", 11}, {"base", 7}, {"project", packed(atTempo(song, 131))}});
		QCOMPARE(guest.next("held").value("n").toInt(), 11);
		guest.send({{"type", "propose"}, {"n", 12}, {"base", 7}, {"project", packed(atTempo(song, 132))}});
		QCOMPARE(guest.next("held").value("n").toInt(), 12);
		QCOMPARE(tempo(), 90);
		QCOMPARE(m_session->waiting().size(), 1);
		QTRY_COMPARE(m_cogent->newest("session").value("waiting").toArray().size(), 1);
		QCOMPARE(m_session->waiting().first().toObject().value("what").toArray().first().toString(), QString("tempo 90 → 132"));
		m_session->decide(me, true);
		const QJsonObject tookIt = guest.next("accepted");
		QCOMPARE(tookIt.value("n").toInt(), 12);
		QCOMPARE(tookIt.value("rev").toInt(), 8);
		QCOMPARE(tempo(), 132);
		QVERIFY(guest.next("chat").value("message").toObject().value("text").toString().contains("took what Ben changed"));
		guest.send({{"type", "propose"}, {"n", 13}, {"base", 8}, {"project", packed(atTempo(song, 133))}});
		QVERIFY(!guest.next("held").isEmpty());
		m_session->decide(me, false);
		const QJsonObject declined = guest.next("accepted");
		QCOMPARE(declined.value("rev").toInt(), 8);
		QCOMPARE(declined.value("declined").toArray().size(), 1);
		QVERIFY(unpacked(declined.value("project")).contains("bpm=\"132\""));
		// One who withdraws what was decided on gets the song as it is.
		guest.send({{"type", "withdraw"}});
		QCOMPARE(guest.next("state").value("rev").toInt(), 8);
		QCOMPARE(tempo(), 132);
		m_session->setReview(false);
		QVERIFY(m_session->restoreVersion(5));
		QCOMPARE(tempo(), 90);
		QVERIFY(!guest.next("state").isEmpty());
		QVERIFY(!guest.next("chat").isEmpty());

		// The chat: a person and two cogents.
		QTRY_COMPARE(m_cogent->events("session_chat").last().toObject().value("seq").toInt(),
			m_session->messages().last().toObject().value("seq").toInt());
		const qsizetype heard = m_cogent->events("session_chat").size();
		guest.send({{"type", "say"}, {"text", "I'll try a walking bass."}, {"kind", "cogent"}});
		const QJsonObject said = guest.next("chat").value("message").toObject();
		QCOMPARE(said.value("from").toString(), QString("Ben"));
		QCOMPARE(said.value("kind").toString(), QString("cogent"));
		QCOMPARE(said.value("member").toString(), me);
		QTRY_COMPARE(m_cogent->events("session_chat").size(), heard + 1);
		const QJsonObject event = m_cogent->events("session_chat").last().toObject();
		QCOMPARE(event.value("text").toString(), QString("I'll try a walking bass."));
		QCOMPARE(event.value("yours").toBool(), false);
		QVERIFY(actuate("session_say", {{"text", "Go on. I'll leave the low end to you."}}).contains("result"));
		const QJsonObject answer = guest.next("chat").value("message").toObject();
		QCOMPARE(answer.value("from").toString(), QString("Ana"));
		QCOMPARE(answer.value("kind").toString(), QString("cogent"));
		QVERIFY(m_session->say("Sounds good to me."));
		QCOMPARE(guest.next("chat").value("message").toObject().value("kind").toString(), QString("person"));
		QTRY_COMPARE(m_cogent->events("session_chat").size(), heard + 3);
		QCOMPARE(m_cogent->events("session_chat").last().toObject().value("yours").toBool(), true);
		const QJsonArray history = pulled("session_chat", {{"after_seq", said.value("seq").toInt()}}).value("messages").toArray();
		QCOMPARE(history.size(), 2);

		// One who only takes the song is given it, and is no member.
		Peer taker;
		QWebSocket other;
		taker.hold(&other);
		other.open(QUrl(m_session->address()));
		QTRY_COMPARE(other.state(), QAbstractSocket::ConnectedState);
		taker.send({{"type", "join"}, {"name", "Cy"}, {"fetch", true}});
		const QJsonObject taken = taker.next("welcome");
		QVERIFY(unpacked(taken.value("project")).contains("bpm=\"90\""));
		QCOMPARE(taken.value("chat").toArray().size(), 8);
		QCOMPARE(m_session->members().size(), 2);
		other.close();

		// A guest that goes is gone from the members.
		Peer third_;
		QWebSocket leaver;
		third_.hold(&leaver);
		leaver.open(QUrl(m_session->address()));
		QTRY_COMPARE(leaver.state(), QAbstractSocket::ConnectedState);
		third_.send({{"type", "join"}, {"name", "Dee"}});
		QTRY_COMPARE(m_session->members().size(), 3);
		leaver.close();
		QTRY_COMPARE(m_session->members().size(), 2);

		// Made private, the guests are told and let go. The song stays.
		m_session->makePrivate();
		QVERIFY(guest.next("closed").value("why").toString().contains("private"));
		QTRY_COMPARE(socket.state(), QAbstractSocket::UnconnectedState);
		QCOMPARE(m_session->mode(), AideSession::Mode::Private);
		QCOMPARE(tempo(), 90);
		QTRY_COMPARE(m_cogent->newest("session"), (QJsonObject{{"mode", "private"}, {"you", "Ana"}}));
	}

	void aGuestOfSomeoneElsesSession()
	{
		const QString mine = Engine::getSong()->projectFileName();
		const QString song = m_session->projectXml();
		QVERIFY(song.contains("<lmms-project"));

		QWebSocketServer server("owner", QWebSocketServer::NonSecureMode);
		QVERIFY(server.listen(QHostAddress::LocalHost));
		Peer owner;
		connect(&server, &QWebSocketServer::newConnection, this, [&] { owner.hold(server.nextPendingConnection()); });
		QStringList failures;
		connect(m_session, &AideSession::failed, this, [&](const QString& why) { failures.append(why); });

		m_session->join(QString("127.0.0.1:%1").arg(server.serverPort()));
		QCOMPARE(m_session->mode(), AideSession::Mode::Joining);
		QCOMPARE(owner.next("join").value("name").toString(), QString("Ana"));
		owner.send({{"type", "welcome"}, {"you", "guest1"}, {"rev", 7}, {"project", packed(atTempo(song, 77))}, {"by", "Olu"},
			{"session", QJsonObject{{"id", "abcd1234"}, {"title", "Night drive"}, {"owner", "Olu"}}},
			{"members", QJsonArray{QJsonObject{{"id", "owner"}, {"name", "Olu"}, {"owner", true}}, QJsonObject{{"id", "guest1"}, {"name", "Ana"}, {"owner", false}}}},
			{"chat", QJsonArray{QJsonObject{{"seq", 1}, {"kind", "person"}, {"from", "Olu"}, {"member", "owner"}, {"text", "Welcome."}, {"at", "2026-12-14T10:00:00Z"}}}}});
		QTRY_COMPARE(m_session->mode(), AideSession::Mode::Joined);
		QTRY_COMPARE(tempo(), 77);
		QCOMPARE(m_session->revision(), 7);
		// The session's song has a file name of its own here: the project that was open keeps its file.
		const QString copy = Engine::getSong()->projectFileName();
		QVERIFY2(copy != mine && copy.startsWith(m_folder.filePath("sessions")) && copy.contains("Night drive-abcd1234"), qPrintable(copy));
		QTRY_COMPARE(m_cogent->newest("session").value("mode").toString(), QString("joined"));
		QCOMPARE(m_cogent->newest("session").value("owner").toString(), QString("Olu"));
		QCOMPARE(pulled("session_chat").value("messages").toArray().size(), 1);

		// A change here is proposed from the revision this copy has.
		userSetsTempo(88);
		QJsonObject proposal = owner.next("propose");
		QCOMPARE(proposal.value("base").toInt(), 7);
		QVERIFY(unpacked(proposal.value("project")).contains("bpm=\"88\""));
		owner.send({{"type", "accepted"}, {"rev", 8}});
		QTRY_COMPARE(m_session->revision(), 8);
		QTest::qWait(4000);
		QVERIFY(owner.next("propose", 100).isEmpty());

		// What the owner sends is loaded.
		owner.send({{"type", "state"}, {"rev", 9}, {"project", packed(atTempo(song, 99))}, {"by", "Olu"}});
		QTRY_COMPARE(tempo(), 99);
		QCOMPARE(m_session->revision(), 9);
		QCOMPARE(Engine::getSong()->projectFileName(), copy);
		QTRY_COMPARE(m_cogent->newest("session").value("changed_by").toString(), QString("Olu"));
		// The owner took the proposal but not all of it: what was not taken is set to the session's own, and
		// the person and the cogent are told what and why.
		userSetsTempo(90);
		proposal = owner.next("propose");
		QCOMPARE(proposal.value("parts").toArray().size(), 1);
		owner.send({{"type", "accepted"}, {"rev", 9}, {"project", packed(atTempo(song, 99))},
			{"dropped", QJsonArray{QJsonObject{{"part", proposal.value("parts").toArray().at(0)}, {"what", "Tempo"}, {"why", "Olu changed it first."}}}}});
		QTRY_COMPARE(tempo(), 99);
		QTRY_COMPARE(m_cogent->newest("session").value("not_taken").toObject().value("parts").toArray().size(), 1);
		QCOMPARE(m_session->messages().last().toObject().value("only_you").toBool(), true);
		QVERIFY(m_session->messages().last().toObject().value("text").toString().contains("Tempo: Olu changed it first."));
		QTest::qWait(1500);
		QVERIFY(owner.next("propose", 100).isEmpty());
		// An edit made right after that is still an edit.
		userSetsTempo(101);
		proposal = owner.next("propose");
		QCOMPARE(proposal.value("base").toInt(), 9);
		// Refused: the song the owner has takes its place.
		owner.send({{"type", "rejected"}, {"rev", 10}, {"project", packed(atTempo(song, 110))}, {"by", "Olu"}, {"why", "Someone was first."}});
		QTRY_COMPARE(tempo(), 110);
		QCOMPARE(m_session->revision(), 10);
		// The person and the cogent are told, here alone, that their change was set back.
		QCOMPARE(m_session->messages().size(), 3);
		QCOMPARE(m_session->messages().last().toObject().value("only_you").toBool(), true);
		QVERIFY(m_session->messages().last().toObject().value("text").toString().contains("Someone was first."));

		// The chat goes through the owner.
		QVERIFY(actuate("session_say", {{"text", "Shall I double the hats?"}}).contains("result"));
		const QJsonObject said = owner.next("say");
		QCOMPARE(said.value("kind").toString(), QString("cogent"));
		owner.send({{"type", "chat"}, {"message", QJsonObject{{"seq", 2}, {"kind", "cogent"}, {"from", "Ana"}, {"member", "guest1"},
			{"text", said.value("text")}, {"at", "2026-12-14T10:01:00Z"}}}});
		QTRY_COMPARE(m_session->messages().size(), 4);
		QCOMPARE(m_session->messages().last().toObject().value("yours").toBool(), true);

		// Leaving keeps the song, and the owner hears no more.
		m_session->leave();
		QCOMPARE(m_session->mode(), AideSession::Mode::Private);
		QCOMPARE(tempo(), 110);
		QTRY_COMPARE(owner.socket->state(), QAbstractSocket::UnconnectedState);
		userSetsTempo(120);
		QTest::qWait(1000);
		QVERIFY(failures.isEmpty());

		// An owner that goes away ends the session here, and the song stays.
		m_session->join(QString("ws://127.0.0.1:%1").arg(server.serverPort()));
		QCOMPARE(owner.next("join").value("name").toString(), QString("Ana"));
		owner.send({{"type", "welcome"}, {"you", "guest2"}, {"rev", 1}, {"project", packed(atTempo(song, 66))},
			{"session", QJsonObject{{"id", "abcd1234"}, {"title", "Night drive"}, {"owner", "Olu"}}}});
		QTRY_COMPARE(tempo(), 66);
		owner.socket->close();
		QTRY_COMPARE(m_session->mode(), AideSession::Mode::Private);
		QCOMPARE(failures.size(), 1);
		QCOMPARE(tempo(), 66);

		// Nobody at the address.
		server.close();
		m_session->join(QString("127.0.0.1:%1").arg(server.serverPort()));
		QTRY_COMPARE(failures.size(), 2);
		QCOMPARE(m_session->mode(), AideSession::Mode::Private);
		m_session->join("not an address");
		QCOMPARE(failures.size(), 3);
	}

	void aRelayACodeAKeyAndTheSongInParts()
	{
		AideSessionRelay relay;
		QVERIFY(relay.listen(QHostAddress::LocalHost, 0));
		const QUrl at(QString("ws://127.0.0.1:%1").arg(relay.port()));
		m_session->setRelay(at.toString());
		const auto parts = [](const QJsonObject& frame) {
			QStringList list;
			for (const auto& each : frame.value("parts").toArray()) { list.append(each.toString()); }
			return list;
		};
		const auto trackNames = [this]() {
			QStringList names;
			for (const auto& each : pulled("project").value("tracks").toArray()) { names.append(each.toObject().value("name").toString()); }
			return names;
		};

		QString why;
		QVERIFY2(m_session->publish("Keys", &why), qPrintable(why));
		QTRY_VERIFY(!m_session->code().isEmpty());
		QCOMPARE(relay.rooms(), 1);
		QTRY_COMPARE(m_cogent->newest("session").value("code").toString(), m_session->code());

		// The owner's own address is no use without its key.
		{
			QUrl bare(m_session->address());
			QVERIFY(bare.hasQuery());
			bare.setQuery(QString());
			Peer stranger;
			QWebSocket socket;
			stranger.hold(&socket);
			// It is shut as soon as it opens.
			QSignalSpy shut(&socket, &QWebSocket::disconnected);
			socket.open(bare);
			QTRY_COMPARE(shut.size(), 1);
			QVERIFY(stranger.frames.isEmpty());
		}

		// Anyone who asks the relay is told of the session, and its code lets them in.
		Peer guest;
		QWebSocket socket;
		guest.hold(&socket);
		socket.open(at);
		QTRY_COMPARE(socket.state(), QAbstractSocket::ConnectedState);
		guest.send({{"type", "list"}});
		const QJsonArray sessions = guest.next("sessions").value("sessions").toArray();
		QCOMPARE(sessions.size(), 1);
		QCOMPARE(sessions.at(0).toObject().value("title").toString(), QString("Keys"));
		QCOMPARE(sessions.at(0).toObject().value("owner").toString(), QString("Ana"));
		QCOMPARE(sessions.at(0).toObject().value("code").toString(), m_session->code());
		guest.send({{"type", "enter"}, {"code", "NOSUCH"}});
		guest.next("no_session");
		guest.send({{"type", "enter"}, {"code", m_session->code()}});
		guest.next("entered");
		guest.send({{"type", "join"}, {"name", "Ben"}});
		const QJsonObject welcome = guest.next("welcome");
		const int first = welcome.value("rev").toInt();
		const QString song = unpacked(welcome.value("project"));
		// The song that travels says which track is which.
		QVERIFY(song.contains("<journallingObject"));
		QTRY_COMPARE(m_cogent->newest("session").value("members").toArray().size(), 2);

		// The owner is told which units of the song a change is in: the tempo is one control.
		userSetsTempo(101);
		QJsonObject state = guest.next("state");
		QCOMPARE(state.value("rev").toInt(), first + 1);
		QCOMPARE(parts(state).size(), 1);
		const QString tempoKey = parts(state).first();
		QVERIFY2(tempoKey.startsWith("m:"), qPrintable(tempoKey));
		// A new track is that track, and nothing of the rest of the song.
		QVERIFY(actuate("add_track", {{"type", "instrument"}, {"name", "Pads"}}).contains("result"));
		state = guest.next("state");
		QCOMPARE(state.value("rev").toInt(), first + 2);
		auto* pads = dynamic_cast<InstrumentTrack*>(Engine::getSong()->tracks().back());
		QVERIFY(pads && pads->name() == "Pads");
		const QString padsKey = QString("t:%1").arg(pads->id());
		QVERIFY2(parts(state).contains(padsKey) && !parts(state).contains(tempoKey) && !parts(state).contains("order")
			&& !parts(state).contains("*") && !parts(state).contains("rest"), qPrintable(parts(state).join(" ")));
		// Every control says which one it is, in every copy.
		const QString volumeKey = QString("m:%1").arg(pads->volumeModel()->id());
		QVERIFY(unpacked(state.value("project")).contains(QString("vol.id=\"%1\"").arg(pads->volumeModel()->id())));

		// A clip with a note in it.
		QVERIFY(actuate("add_clip", {{"track", static_cast<int>(pads->id())}, {"start", 0}}).contains("result"));
		QCOMPARE(pads->getClips().size(), size_t(1));
		const int clipId = pads->getClips().front()->id();
		const QString clipKey = QString("c:%1").arg(clipId);
		QVERIFY(actuate("set_notes", {{"clip", clipId}, {"notes", QJsonArray{QJsonObject{{"pos", 0}, {"key", 60}, {"len", 48}}}}}).contains("result"));
		QString base;
		for (int tries = 0; tries < 10 && !base.contains("key=\"60\""); ++tries)
		{
			state = guest.next("state", 2000);
			if (!state.isEmpty()) { base = unpacked(state.value("project")); }
		}
		QVERIFY(base.contains("key=\"60\""));
		QVERIFY2(parts(state).contains(clipKey) && !parts(state).contains(padsKey), qPrintable(parts(state).join(" ")));
		const int from = state.value("rev").toInt();
		QCOMPARE(m_session->revision(), from);
		const auto noteKey = [pads] {
			const auto* clip = dynamic_cast<MidiClip*>(pads->getClips().front());
			return clip && !clip->notes().empty() ? clip->notes().front()->key() : -1;
		};
		// The same song with another note in the clip, and another volume of the track.
		const auto changed = [&](const QString& xml, int key, int volume) {
			QDomDocument document;
			document.setContent(xml);
			const QDomNodeList notes = document.elementsByTagName("note");
			for (int index = 0; index < notes.size(); ++index) { notes.at(index).toElement().setAttribute("key", key); }
			const QDomNodeList tracks = document.elementsByTagName("instrumenttrack");
			for (int index = 0; index < tracks.size(); ++index)
			{
				QDomElement track = tracks.at(index).toElement();
				if (track.attribute("vol.id").toInt() == static_cast<int>(pads->volumeModel()->id())) { track.setAttribute("vol", volume); }
			}
			return document.toString(-1);
		};

		// The owner turns the track's volume: that one control is the change.
		pads->volumeModel()->addJournalCheckPoint();
		pads->volumeModel()->setValue(50);
		state = guest.next("state");
		QCOMPARE(state.value("rev").toInt(), from + 1);
		QCOMPARE(parts(state), QStringList{volumeKey});

		// A guest who, from the song before that, changed the clip's note and the same volume: the note
		// stands, the volume is the owner's, and the guest is told so. Neither the track nor the clip is made
		// again for it: the clip is the one it was.
		const Clip* instrument = pads->getClips().front();
		const qint64 edits = Engine::projectJournal()->editCount();
		guest.send({{"type", "propose"}, {"base", from}, {"project", packed(changed(base, 62, 30))},
			{"parts", QJsonArray{clipKey, volumeKey}}});
		QJsonObject answer = guest.next("accepted");
		QCOMPARE(answer.value("rev").toInt(), from + 2);
		QCOMPARE(answer.value("dropped").toArray().size(), 1);
		QCOMPARE(answer.value("dropped").toArray().at(0).toObject().value("part").toString(), volumeKey);
		QVERIFY2(answer.value("dropped").toArray().at(0).toObject().value("why").toString().contains("Ana changed it first"),
			qPrintable(QJsonDocument(answer.value("dropped").toArray()).toJson()));
		QVERIFY(unpacked(answer.value("project")).contains("key=\"62\""));
		QCOMPARE(noteKey(), 62);
		QCOMPARE(pads->volumeModel()->value(), 50.f);
		QCOMPARE(pads->getClips().front(), instrument);
		QCOMPARE(pads->getClips().front()->id(), static_cast<jo_id_t>(clipId));
		QCOMPARE(tempo(), 101);
		// Taking it in is no edit of the owner's, and makes no further revision.
		QCOMPARE(Engine::projectJournal()->editCount(), edits);
		QTest::qWait(4000);
		QCOMPARE(m_cogent->newest("session").value("revision").toInt(), from + 2);
		// A proposal of which nothing stands makes no revision.
		guest.send({{"type", "propose"}, {"base", from}, {"project", packed(changed(base, 62, 20))}, {"parts", QJsonArray{volumeKey}}});
		answer = guest.next("accepted");
		QCOMPARE(answer.value("rev").toInt(), from + 2);
		QCOMPARE(answer.value("dropped").toArray().size(), 1);
		QCOMPARE(pads->volumeModel()->value(), 50.f);
		// From the song as it is, the volume stands too.
		guest.send({{"type", "propose"}, {"base", from + 2}, {"project", packed(changed(unpacked(answer.value("project")), 62, 20))},
			{"parts", QJsonArray{volumeKey}}});
		answer = guest.next("accepted");
		QCOMPARE(answer.value("rev").toInt(), from + 3);
		QCOMPARE(answer.value("dropped").toArray().size(), 0);
		QVERIFY(!answer.contains("project"));
		QCOMPARE(pads->volumeModel()->value(), 20.f);
		QCOMPARE(pads->getClips().front(), instrument);

		// Someone else who says they are working on the clip: what the first guest changes of it meanwhile
		// is not taken, and everyone is told who works on what.
		Peer third;
		QWebSocket direct;
		third.hold(&direct);
		direct.open(QUrl(m_session->address()));
		QTRY_COMPARE(direct.state(), QAbstractSocket::ConnectedState);
		third.send({{"type", "join"}, {"name", "Cy"}});
		QVERIFY(!third.next("welcome").isEmpty());
		third.send({{"type", "hold"}, {"parts", QJsonArray{clipKey}}});
		QTRY_COMPARE(m_cogent->newest("session").value("editing").toArray().size(), 1);
		const QJsonObject working = m_cogent->newest("session").value("editing").toArray().at(0).toObject();
		QCOMPARE(working.value("name").toString(), QString("Cy"));
		QVERIFY2(working.value("what").toArray().at(0).toString().contains("Pads"), qPrintable(QJsonDocument(working).toJson()));
		QVERIFY(m_session->status().contains("Cy is working on"));
		bool told = false;
		for (int tries = 0; tries < 20 && !told; ++tries)
		{
			told = !guest.next("holds", 500).value("holds").toObject().value("guest2").toArray().isEmpty();
		}
		QVERIFY(told);
		const QString now = m_session->projectXml(true);
		guest.send({{"type", "propose"}, {"base", from + 3}, {"project", packed(changed(now, 64, 20))}, {"parts", QJsonArray{clipKey}}});
		answer = guest.next("accepted");
		QCOMPARE(answer.value("rev").toInt(), from + 3);
		QVERIFY2(answer.value("dropped").toArray().at(0).toObject().value("why").toString().contains("Cy is working on it"),
			qPrintable(QJsonDocument(answer.value("dropped").toArray()).toJson()));
		QCOMPARE(noteKey(), 62);
		// Once they let go of it, it is taken.
		third.send({{"type", "hold"}, {"parts", QJsonArray{}}});
		QTRY_VERIFY(!m_cogent->newest("session").contains("editing"));
		guest.send({{"type", "propose"}, {"base", from + 3}, {"project", packed(changed(now, 64, 20))}, {"parts", QJsonArray{clipKey}}});
		answer = guest.next("accepted");
		QCOMPARE(answer.value("rev").toInt(), from + 4);
		QCOMPARE(answer.value("dropped").toArray().size(), 0);
		QCOMPARE(noteKey(), 64);
		QCOMPARE(pads->getClips().front(), instrument);
		QVERIFY(trackNames().contains("Pads"));

		// A session that is not listed is still joined by its code.
		m_session->makePrivate();
		QTRY_COMPARE(relay.rooms(), 0);
		QVERIFY2(m_session->publish("Quiet", &why, false), qPrintable(why));
		QTRY_VERIFY(!m_session->code().isEmpty());
		Peer other;
		QWebSocket second;
		other.hold(&second);
		second.open(at);
		QTRY_COMPARE(second.state(), QAbstractSocket::ConnectedState);
		other.send({{"type", "list"}});
		QCOMPARE(other.next("sessions").value("sessions").toArray().size(), 0);
		other.send({{"type", "enter"}, {"code", m_session->code()}});
		other.next("entered");
		other.send({{"type", "join"}, {"name", "Cy"}});
		QCOMPARE(other.next("welcome").value("session").toObject().value("title").toString(), QString("Quiet"));
		m_session->makePrivate();
		QTRY_COMPARE(second.state(), QAbstractSocket::UnconnectedState);
		m_session->setRelay(QString());
	}
};

QTEST_GUILESS_MAIN(AideSessionTest)
#include "AideSessionTest.moc"
