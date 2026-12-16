/*
 * AideLiveSession.cpp - LMMS without its window, connected to a real cogent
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

// The engine, a new project and the AIDE surface, with a script in the
// user's place. It reads one JSON object per line on standard input:
//
//   {"chat": "text"}                     what the user types in the chat
//   {"set": {"id": 12, "value": 60}}     the user turns a control
//   {"project": true}                    print the whole project, as a pull of it answers
//   {"quit": true}
//
// The session, which this copy has like any LMMS (doc/aide-session.md):
//
//   {"publish": "title"}                 the user makes the session public
//   {"private": true}                    and private again
//   {"join": "ws://host:port"}           the user joins someone's session
//   {"fork": {"from": "ws://host:port", "public": false}}   takes a session's song and leaves; public: as a session of its own
//   {"leave": true}                      the user leaves the session they joined
//   {"say": "text"}                      the user writes in the session's chat
//   {"tempo": 140}                       the user sets the tempo
//   {"open": "/path/to.mmp"}             the user opens a project
//   {"track": "Pads"}                    the user adds an instrument track with this name; with "pattern": true, a pattern track
//   {"undo": true}                       the user undoes
//   {"remove": 12}                       the user removes the track with this id
//   {"review": true}                     the owner is asked before others' changes go in, or (false) is not
//   {"decide": {"name": "Ben", "take": true}}   the owner takes what waits from a guest, or declines it
//   {"restore": 3}                       the owner goes back to this version of the song
//   {"session": true}                    print where the session stands
//
// With `--window` it is LMMS with its whole window, drawn on no screen, and
// the script has a mouse as well. A chat message then carries what the user
// has in front of them, as the chat window sends it.
//
//   {"point": {"id": 12}}                the pointer comes to rest on a control's knob, a track or a clip
//   {"point": {"window": "piano_roll", "tool": "Erase"}}    or on a tool of a window's toolbar
//   {"click": {...}}                     the same, and a click there
//   {"front": "mixer"}                   the user brings a window to the front
//   {"session_ui": {"click": "publish"}} the user clicks a button of the Session window: publish, join, fork, leave, refresh, restore, take, decline
//   {"session_ui": {"choose": "Jam"}}    the user picks the session whose line holds this in the window's list
//   {"session_ui": {"choose": "1. Ana", "in": "versions"}}    or a line of another list: versions, waiting
//   {"session_ui": {"review": true}}     the user checks or clears the box to be asked before others' changes go in
//   {"session_ui": {"write": "text"}}    the user writes in the window's chat with everyone
//   {"session_ui": {"list": true}}       print the lines of that list
//   {"view": true}                       print what the `view` sensor says now
//   {"picture": "/path/to.png"}          save what LMMS's window shows
//
// and prints one JSON object per line: `connection` (the link, with `status`
// in words), `chat` (each message as it joins the thread), `chat_state`,
// `session` (where the session stands, each time that changes), `session_chat`
// (each message of the session's chat), `session_failed`, `acted` (each action of the cogent's, with LMMS's answer), `pulled` (each
// pull of the cogent's, with LMMS's answer, and the size of audio in place of
// the audio), `error` and `project`. After each `sweep_control` that LMMS
// took it prints `swept`: the values the control went through. With a window
// it prints `pointed` or `clicked` (what LMMS says is there), `view`, and
// `marks` after each `point_at`: how many marks are on the screen.
//
//   AideLiveSession CONFIG_FILE [--window]
//
// CONFIG_FILE is an LMMS configuration of its own, so the user's is not
// read or written. Where it connects is the AIDE SDK's to say, from the
// environment: the cogent of the account `softmax login` saved (or of
// SOFTMAX_TOKEN), or, with AIDE_RELAY_URL and AIDE_WORKSPACE_ID, a relay
// that stands in for Softmax's.

#include <QApplication>
#include <QCheckBox>
#include <QCursor>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QListWidget>
#include <QTextBrowser>
#include <QTabWidget>
#include <QPushButton>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMouseEvent>
#include <QSocketNotifier>
#include <QTimer>
#include <QToolButton>
#include <cstdio>
#include <memory>
#include <unistd.h>

#include "AideDescribe.h"
#include "AideSession.h"
#include "AideSessionView.h"
#include "AideSurface.h"
#include "AutomatableModel.h"
#include "AutomationEditor.h"
#include "ClipView.h"
#include "ConfigManager.h"
#include "MidiClip.h"
#include "Note.h"
#include "Clip.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "MixerView.h"
#include "ModelView.h"
#include "NotePlayHandle.h"
#include "PatternEditor.h"
#include "PianoRoll.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "SongEditor.h"
#include "Track.h"
#include "TrackView.h"

using namespace lmms;

namespace {

void say(const QJsonObject& line)
{
	std::puts(QJsonDocument(line).toJson(QJsonDocument::Compact).constData());
	std::fflush(stdout);
}

QJsonObject shown(const softmax::aide::AideError& error)
{
	QJsonObject line{{"kind", error.kind}, {"message", error.message}};
	if (!error.data.isEmpty()) { line.insert("data", error.data); }
	return line;
}

// LMMS's answer to an action or a pull, with the size of audio in place of the audio.
QJsonObject shown(const AideResult& result)
{
	if (!result.ok()) { return {{"error", shown(*result.error)}}; }
	QJsonObject value = result.value.toObject();
	const bool keepWave = qEnvironmentVariableIsSet("LMMS_TEST_KEEP_WAV") && value.value("mime") == "audio/wav";
	if (value.contains("base64") && !keepWave)
	{
		value.insert("base64", QString("(%1 characters)").arg(value.value("base64").toString().size()));
	}
	return {{"value", result.value.isObject() ? QJsonValue(value) : result.value}};
}

// What the user does to a control: a checkpoint, then the new value, as a
// knob's widget does it.
QJsonObject userSets(const QJsonObject& args)
{
	auto control = dynamic_cast<AutomatableModel*>(aide::objectOf(args.value("id")));
	if (!control) { return {{"ok", false}, {"error", "No control has that id."}}; }
	control->addJournalCheckPoint();
	control->setValue(static_cast<float>(args.value("value").toDouble()));
	return {{"ok", true}, {"value", control->value<float>()}};
}

// The values a control goes through while the cogent sweeps it, printed when the motion is over.
void watchSweep(const QJsonObject& answer)
{
	const QJsonValue id = answer.value("control").toObject().value("id");
	auto values = std::make_shared<QJsonArray>();
	auto* timer = new QTimer(qApp);
	QObject::connect(timer, &QTimer::timeout, [id, values] {
		auto control = dynamic_cast<AutomatableModel*>(aide::objectOf(id));
		if (control && (values->isEmpty() || values->last().toDouble() != control->value<float>())) { values->append(control->value<float>()); }
	});
	timer->start(20);
	QTimer::singleShot(answer.value("moves_for_ms").toInt() + 300, timer, [id, values, timer] {
		say({{"swept", QJsonObject{{"id", id}, {"values", *values}}}});
		timer->deleteLater();
	});
}

QWidget* windowNamed(const QString& name)
{
	gui::GuiApplication* gui = gui::getGUI();
	if (name == "song_editor") { return gui->songEditor(); }
	if (name == "pattern_editor") { return gui->patternEditor(); }
	if (name == "piano_roll") { return gui->pianoRoll(); }
	if (name == "automation_editor") { return gui->automationEditor(); }
	if (name == "mixer") { return gui->mixerView(); }
	if (name == "session") { return gui->getAideSessionView(); }
	return nullptr;
}

// What the script's mouse goes to: a tool of a window's toolbar by the start of its name, or the widget on
// the screen that draws the control, track or clip with an id.
QWidget* widgetFor(const QJsonObject& args)
{
	if (args.contains("tool"))
	{
		QWidget* window = windowNamed(args.value("window").toString());
		if (!window) { return nullptr; }
		for (QToolButton* each : window->findChildren<QToolButton*>())
		{
			if (each->isVisible() && each->defaultAction()
				&& each->defaultAction()->text().remove('&').startsWith(args.value("tool").toString(), Qt::CaseInsensitive))
			{
				return each;
			}
		}
		return nullptr;
	}
	JournallingObject* object = aide::objectOf(args.value("id"));
	if (!object) { return nullptr; }
	for (QWidget* each : QApplication::allWidgets())
	{
		if (!each->isVisible()) { continue; }
		auto* clip = dynamic_cast<gui::ClipView*>(each);
		if (clip && clip->getClip() == object) { return each; }
		// A track's row, where its name is and not where its clips are.
		auto* row = dynamic_cast<gui::TrackView*>(each);
		if (row && row->getTrack() == object) { return row->getTrackSettingsWidget(); }
		auto* view = dynamic_cast<gui::ModelView*>(each);
		if (view && dynamic_cast<JournallingObject*>(view->model()) == object && !row) { return each; }
	}
	return nullptr;
}

// The user's mouse: it comes to rest on a widget, and may click there.
QJsonObject userPoints(const QJsonObject& args, bool click)
{
	QWidget* widget = widgetFor(args);
	if (!widget) { return {{"ok", false}, {"error", "Nothing on the screen draws that."}}; }
	const QPoint where = widget->mapToGlobal(widget->rect().center());
	QCursor::setPos(where);
	if (click)
	{
		for (const QEvent::Type type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease})
		{
			QMouseEvent event(type, widget->rect().center(), where, Qt::LeftButton,
				type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
			QApplication::sendEvent(widget, &event);
		}
	}
	return {{"ok", true}, {"at", aide::describeWidget(widget, where)}};
}

} // namespace

int main(int argc, char** argv)
{
	const bool window = argc == 3 && QByteArray(argv[2]) == "--window";
	if (argc != 2 && !window)
	{
		std::fputs("usage: AideLiveSession CONFIG_FILE [--window]\n", stderr);
		return 2;
	}
	// The whole window, on no screen unless the caller names one.
	if (window && !qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) { qputenv("QT_QPA_PLATFORM", "offscreen"); }
	const std::unique_ptr<QCoreApplication> application(window ? new QApplication(argc, argv) : new QCoreApplication(argc, argv));
	ConfigManager::inst()->loadConfigFile(QString::fromLocal8Bit(argv[1]));
	// As main() does: the cogent may pull a render, which plays notes.
	NotePlayHandleManager::init();
	std::unique_ptr<AideSurface> own;
	AideSurface* found = nullptr;
	if (window)
	{
		// The window makes its surface as it does for a user.
		qunsetenv("LMMS_AIDE");
		new gui::GuiApplication();
		found = gui::getGUI()->findChild<AideSurface*>();
		if (!found)
		{
			std::fputs("This build of LMMS has no AIDE surface in its window.\n", stderr);
			return 2;
		}
	}
	else
	{
		Engine::init(false);
		own = std::make_unique<AideSurface>();
		registerAideSensors(*own);
		registerAideActuators(*own);
		found = own.get();
	}
	AideSurface& surface = *found;
	// The window makes its session too.
	AideSession* session = surface.findChild<AideSession*>();
	if (!session)
	{
		session = new AideSession(&surface);
		registerAideSession(surface, *session);
	}
	Engine::getSong()->createNewProject();
	Engine::projectJournal()->setJournalling(true);
	if (window)
	{
		gui::getGUI()->mainWindow()->resize(1280, 800);
		gui::getGUI()->mainWindow()->show();
	}

	using namespace softmax::aide;
	Aide* aide = surface.aide();
	const auto sayConnection = [](const AideConnection& connection) {
		QJsonObject line{{"status", connection.status}, {"present", connection.present}, {"ready", connection.ready}};
		if (!connection.workspace.isEmpty()) { line.insert("workspace", connection.workspace); }
		if (connection.error) { line.insert("error", shown(*connection.error)); }
		say({{"connection", line}});
	};
	QObject::connect(aide, &Aide::connectionChanged, sayConnection);
	// A relay on this machine has answered before this line is reached: say where the link stands now.
	sayConnection(aide->connection());
	QObject::connect(aide, &Aide::errorOccurred, [](const AideError& error) { say({{"error", shown(error)}}); });
	QObject::connect(aide->chat(), &AideChat::messageAdded, [](const AideMessage& message) { say({{"chat", message.json}}); });
	QObject::connect(aide->chat(), &AideChat::stateChanged, [](const AideChatState& state) {
		QJsonObject line{{"busy", state.busy}};
		if (!state.activity.isEmpty()) { line.insert("activity", state.activity); }
		if (state.error) { line.insert("error", shown(*state.error)); }
		say({{"chat_state", line}});
	});
	// A message the cogent did not take: why, so that the script need not wait for an answer to it.
	QObject::connect(aide->chat(), &AideChat::changed, [aide] {
		for (const AidePendingMessage& pending : aide->chat()->pending())
		{
			if (!pending.error) { continue; }
			say({{"not_sent", QJsonObject{{"text", pending.text}, {"error", shown(*pending.error)}}}});
			aide->chat()->discard(pending.id);
			return;
		}
	});
	QObject::connect(&surface, &AideSurface::acted, [](const QString& actuator, const QJsonObject& args, const AideResult& result) {
		say({{"acted", QJsonObject{{"actuator", actuator}, {"args", args}, {"answer", shown(result)}}}});
		if (actuator == "sweep_control" && result.ok()) { watchSweep(result.value.toObject()); }
		if (actuator == "point_at" && result.ok())
		{
			// Once the mark has been laid out and drawn.
			QTimer::singleShot(200, qApp, [] {
				int marks = 0;
				for (const QWidget* each : gui::getGUI()->mainWindow()->findChildren<QWidget*>("aide_mark")) { marks += each->isVisible(); }
				say({{"marks", marks}});
			});
		}
	});
	QObject::connect(&surface, &AideSurface::pulled, [](const QString& sensor, const QJsonObject& args, const AideResult& result) {
		say({{"pulled", QJsonObject{{"sensor", sensor}, {"args", args}, {"answer", shown(result)}}}});
	});

	const auto saySession = [session] {
		QJsonObject line = session->describe();
		line.insert("tempo", Engine::getSong()->getTempo());
		line.insert("file", Engine::getSong()->projectFileName());
		say({{"session", line}});
	};
	QObject::connect(session, &AideSession::changed, saySession);
	QObject::connect(session, &AideSession::songReplaced, saySession);
	QObject::connect(session, &AideSession::messageAdded, [](const QJsonObject& message) { say({{"session_chat", message}}); });
	QObject::connect(session, &AideSession::failed, [](const QString& why) { say({{"session_failed", why}}); });

	QSocketNotifier readable(fileno(stdin), QSocketNotifier::Read);
	const auto obey = [&](const QByteArray& line) {
		const QJsonObject command = QJsonDocument::fromJson(line).object();
		const bool mouse = command.contains("session_ui") || command.contains("point") || command.contains("click") || command.contains("front")
			|| command.contains("view") || command.contains("picture");
		if (mouse && !window) { say({{"error", QJsonObject{{"kind", "invalid"}, {"message", "That needs --window."}}}}); }
		else if (command.contains("chat"))
		{
			aide->chat()->send(command.value("chat").toString(), window ? aide::describeView() : QJsonObject());
		}
		else if (command.contains("session_ui"))
		{
			// The user at the Session window: its list of public sessions and its buttons, as they are on the screen.
			const QJsonObject asked = command.value("session_ui").toObject();
			QWidget* view = gui::getGUI()->getAideSessionView();
			auto* list = view->findChild<QListWidget*>(asked.value("in").toString("sessions"));
			QJsonArray lines;
			for (int row = 0; row < list->count(); ++row) { lines.append(list->item(row)->text()); }
			bool ok = true;
			if (asked.contains("click"))
			{
				auto* button = view->findChild<QPushButton*>(asked.value("click").toString());
				ok = button && button->isEnabled();
				if (ok) { button->click(); }
			}
			else if (asked.contains("choose"))
			{
				ok = false;
				for (int row = 0; row < list->count() && !ok; ++row)
				{
					ok = list->item(row)->text().contains(asked.value("choose").toString());
					if (ok) { list->setCurrentRow(row); }
				}
			}
			else if (asked.contains("review"))
			{
				auto* box = view->findChild<QCheckBox*>("review");
				if (box->isChecked() != asked.value("review").toBool()) { box->click(); }
			}
			else if (asked.contains("write"))
			{
				// The user types in the chat with everyone, and presses Return.
				auto* input = view->findChild<QLineEdit*>("everyone_input");
				ok = input && input->isEnabled();
				if (ok)
				{
					input->setText(asked.value("write").toString());
					emit input->returnPressed();
				}
			}
			// Its two chats: the tabs, and each chat as it is drawn.
			auto* chats = view->findChild<QTabWidget*>("chats");
			QJsonArray tabs, drawn;
			for (int tab = 0; tab < chats->count(); ++tab)
			{
				tabs.append(chats->tabText(tab));
				const auto* browser = chats->widget(tab)->findChild<QTextBrowser*>();
				drawn.append(browser ? browser->toHtml() : QString());
			}
			if (asked.contains("tab")) { chats->setCurrentIndex(asked.value("tab").toInt()); }
			say({{"session_ui", QJsonObject{{"ok", ok}, {"list", lines}, {"shown", list->isVisibleTo(view)},
				{"versions_shown", chats->isTabVisible(2)},
				{"tabs", tabs}, {"chats", drawn}}}});
		}
		else if (command.contains("point")) { say({{"pointed", userPoints(command.value("point").toObject(), false)}}); }
		else if (command.contains("click")) { say({{"clicked", userPoints(command.value("click").toObject(), true)}}); }
		else if (command.contains("front"))
		{
			QWidget* inside = windowNamed(command.value("front").toString());
			if (inside)
			{
				inside->parentWidget()->show();
				inside->show();
				gui::getGUI()->mainWindow()->workspace()->setActiveSubWindow(qobject_cast<QMdiSubWindow*>(inside->parentWidget()));
			}
			say({{"front", QJsonObject{{"ok", inside != nullptr}}}});
		}
		else if (command.contains("view")) { say({{"view", aide::describeView()}}); }
		else if (command.contains("picture"))
		{
			say({{"picture", QJsonObject{{"ok", gui::getGUI()->mainWindow()->grab().save(command.value("picture").toString())}}}});
		}
		else if (command.contains("publish"))
		{
			QString why;
			if (!session->publish(command.value("publish").toString(), &why)) { say({{"session_failed", why}}); }
		}
		else if (command.contains("private")) { session->makePrivate(); }
		else if (command.contains("join")) { session->join(command.value("join").toString()); }
		else if (command.contains("fork"))
		{
			const QJsonObject fork = command.value("fork").toObject();
			session->join(fork.value("from").toString(), true, fork.value("public").toBool());
		}
		else if (command.contains("leave")) { session->leave(); }
		else if (command.contains("say")) { say({{"said", session->say(command.value("say").toString())}}); }
		else if (command.contains("tempo"))
		{
			// As the tempo box does it: a checkpoint, then the value.
			Engine::getSong()->tempoModel().addJournalCheckPoint();
			Engine::getSong()->tempoModel().setValue(command.value("tempo").toInt());
			say({{"tempo", Engine::getSong()->getTempo()}});
		}
		else if (command.contains("track"))
		{
			// As the song editor's menu does it: a checkpoint of the song, then the track.
			Engine::getSong()->addJournalCheckPoint();
			Track* track = Track::create(command.value("pattern").toBool() ? Track::Type::Pattern : Track::Type::Instrument, Engine::getSong());
			track->setName(command.value("track").toString());
			say({{"track", static_cast<qint64>(track->id())}});
		}
		else if (command.contains("open"))
		{
			Engine::getSong()->loadProject(command.value("open").toString());
			say({{"opened", Engine::getSong()->projectFileName()}});
		}
		else if (command.contains("remove"))
		{
			// As a track's own menu does it: a checkpoint of the song, then the track goes.
			auto* track = dynamic_cast<Track*>(aide::objectOf(command.value("remove")));
			if (track)
			{
				Engine::getSong()->addJournalCheckPoint();
				aideRemoveTrack(track);
			}
			say({{"removed", track != nullptr}});
		}
		else if (command.contains("undo"))
		{
			Engine::projectJournal()->undo();
			say({{"undone", true}});
		}
		else if (command.contains("review")) { session->setReview(command.value("review").toBool()); }
		else if (command.contains("decide"))
		{
			const QJsonObject asked = command.value("decide").toObject();
			for (const auto& each : session->waiting())
			{
				if (each.toObject().value("name") == asked.value("name")) { session->decide(each.toObject().value("member").toString(), asked.value("take").toBool()); }
			}
		}
		else if (command.contains("restore"))
		{
			QString why;
			if (!session->restoreVersion(command.value("restore").toInt(), &why)) { say({{"session_failed", why}}); }
		}
		else if (command.contains("clip"))
		{
			// As a double click in the track's lane does it: a checkpoint of the track, then the clip.
			auto* track = dynamic_cast<Track*>(aide::objectOf(command.value("clip")));
			if (!track) { say({{"clip", 0}}); return; }
			track->addJournalCheckPoint();
			Clip* clip = track->createClip(TimePos(command.value("at").toInt()));
			say({{"clip", static_cast<qint64>(clip->id())}});
		}
		else if (command.contains("notes"))
		{
			// As the piano roll does it: a checkpoint of the clip, then its notes. Here one note, of this key.
			const QJsonObject asked = command.value("notes").toObject();
			auto* clip = dynamic_cast<MidiClip*>(aide::objectOf(asked.value("clip")));
			if (!clip) { say({{"notes", false}}); return; }
			clip->addJournalCheckPoint();
			clip->clearNotes();
			clip->addNote(Note(TimePos(48), TimePos(0), asked.value("key").toInt()), false);
			say({{"notes", true}});
		}
		else if (command.contains("session")) { saySession(); }
		else if (command.contains("set")) { say({{"set", userSets(command.value("set").toObject())}}); }
		else if (command.contains("project")) { say({{"project", aide::describeProject(AideDetail::Everything)}}); }
		else if (command.contains("quit")) { application->quit(); }
		else { say({{"error", QJsonObject{{"kind", "invalid"}, {"message", "Not a command: " + QString::fromUtf8(line.trimmed())}}}}); }
	};
	// Standard input is read as it comes and cut into lines here: commands sent together arrive together, and a
	// reader that keeps the later ones to itself would leave them unread until something more arrived.
	QByteArray unread;
	QObject::connect(&readable, &QSocketNotifier::activated, [&] {
		char chunk[65536];
		const auto got = ::read(fileno(stdin), chunk, sizeof chunk);
		if (got <= 0)
		{
			// The script closed its end: the session is over.
			readable.setEnabled(false);
			application->quit();
			return;
		}
		unread.append(chunk, got);
		for (auto end = unread.indexOf('\n'); end >= 0; end = unread.indexOf('\n'))
		{
			const QByteArray line = unread.left(end);
			unread.remove(0, end + 1);
			if (!line.trimmed().isEmpty()) { obey(line); }
		}
	});

	// As main() does, once the first project is there.
	if (window) { gui::getGUI()->connectCogent(); }
	else { surface.start(); }
	say({{"ready", true}});
	const int result = application->exec();
	// A window is not taken down: LMMS's own way out is through its main(), which this is not.
	if (window) { std::_Exit(result); }
	own.reset();
	Engine::destroy();
	NotePlayHandleManager::free();
	return result;
}
