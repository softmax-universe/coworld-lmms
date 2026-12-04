/*
 * AideViewTest.cpp - what the cogent is told the user sees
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

#include <QApplication>
#include <QFile>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTextTable>
#include <QtTest>

#include "AideChatView.h"
#include "AideDescribe.h"
#include "AideSurface.h"
#include "AudioDummy.h"
#include "AudioEngine.h"
#include "AutomationEditor.h"
#include "ClipView.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "InstrumentTrack.h"
#include "InstrumentTrackView.h"
#include "InstrumentTrackWindow.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "MixerView.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "PatternStore.h"
#include "PianoRoll.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "SongEditor.h"
#include "TrackView.h"

using namespace lmms;
using namespace lmms::gui;

// LMMS with its real window, drawn nowhere: main() below asks Qt for a screen
// that is not one. The user's part is played through the window's own
// classes, as its menus, clicks and drags do. The surface is never connected.
class AideViewTest : public QObject
{
	Q_OBJECT
private:
	AideSurface* m_surface = nullptr;
	QTemporaryDir m_home;
	qint64 m_track = 0, m_clip = 0;

	QJsonObject view() { return m_surface->readSensor("view").toObject(); }

	QStringList windows()
	{
		QStringList kinds;
		for (const auto& window : view().value("windows").toArray())
		{
			kinds.append(window.toObject().value("window").toString());
		}
		return kinds;
	}

	// True when the watcher says, within its next two looks, that the view changed.
	bool noticed(QSignalSpy& due)
	{
		const auto told = [&due] {
			for (const auto& signal : due) { if (signal.at(0).toString() == "view") { return true; } }
			return false;
		};
		const bool seen = QTest::qWaitFor(told, 1000);
		due.clear();
		return seen;
	}

	QJsonObject actuate(const QString& actuator, const QJsonObject& args)
	{
		const QJsonObject answer = m_surface->act({{"kind", "actuate"}, {"actuator", actuator}, {"args", args}});
		if (!answer.value("ok").toBool()) { qWarning() << actuator << answer; }
		return answer.value("result").toObject();
	}

	void front(QWidget* window)
	{
		window->parentWidget()->show();
		window->show();
		getGUI()->mainWindow()->workspace()->setActiveSubWindow(qobject_cast<QMdiSubWindow*>(window->parentWidget()));
	}

private slots:
	void initTestCase()
	{
		// Nothing of the user's: its own configuration and working directory, and no devices.
		QVERIFY(m_home.isValid());
		QVERIFY(QDir(m_home.path()).mkdir("work"));
		QFile config(m_home.filePath("lmmsrc.xml"));
		QVERIFY(config.open(QIODevice::WriteOnly));
		config.write(QString(
			"<?xml version=\"1.0\"?>\n<!DOCTYPE lmms-config-file>\n<lmms>\n"
			"  <app configured=\"1\" nommpz=\"1\" disablebackup=\"1\" openlastproject=\"0\"/>\n"
			"  <audioengine audiodev=\"Dummy (no sound output)\" mididev=\"Dummy (no MIDI support)\"/>\n"
			"  <paths workingdir=\"%1/work/\"/>\n  <ui enableautosave=\"0\"/>\n</lmms>\n").arg(m_home.path()).toUtf8());
		config.close();
		ConfigManager::inst()->loadConfigFile(config.fileName());

		// The window would make a surface of its own, and connect it to the user's cogent.
		qputenv("LMMS_AIDE", "0");
		NotePlayHandleManager::init();
		new GuiApplication();
		// The silent devices, by the names LMMS knows them by: under any other it opens the default one.
		QCOMPARE(Engine::audioEngine()->audioDevName(), AudioDummy::name());
		Engine::getSong()->createNewProject();
		Engine::projectJournal()->setJournalling(true);

		m_surface = new AideSurface(this);
		registerAideSensors(*m_surface);
		registerAideView(*m_surface);
		registerAideActuators(*m_surface);

		const QJsonObject track = actuate("add_track", {{"type", "instrument"}, {"name", "Bass"}});
		m_track = track.value("id").toInteger();
		const QJsonObject clip = actuate("add_clip", {{"track", m_track}, {"start", 0}});
		m_clip = clip.value("id").toInteger();
		actuate("set_notes", {{"clip", m_clip}, {"notes", QJsonArray{
			QJsonObject{{"pos", 0}, {"len", 48}, {"key", 36}}, QJsonObject{{"pos", 48}, {"len", 48}, {"key", 39}},
			QJsonObject{{"pos", 96}, {"len", 48}, {"key", 43}}}}});
		QVERIFY(m_track && m_clip);
		getGUI()->mainWindow()->show();
		QVERIFY(QTest::qWaitForWindowExposed(getGUI()->mainWindow()));
	}

	void theSensorIsOfferedWithTheOthers()
	{
		QStringList names;
		for (const auto& sensor : m_surface->affordances().value("sensors").toArray())
		{
			names.append(sensor.toObject().value("name").toString());
		}
		QVERIFY2(names.contains("view"), qPrintable(names.join(", ")));
	}

	void theOpenWindowsAreListedFrontFirst()
	{
		GuiApplication* gui = getGUI();
		// A new project opens on the song editor, with the three editors below closed.
		QVERIFY2(windows().contains("song_editor"), qPrintable(windows().join(", ")));
		QVERIFY(!windows().contains("piano_roll"));
		QVERIFY(!view().contains("piano_roll"));

		QSignalSpy due(m_surface, &AideSurface::sensorDue);
		front(gui->mixerView());
		QCOMPARE(windows().first(), "mixer");
		QVERIFY(noticed(due));

		front(gui->songEditor());
		QCOMPARE(windows().first(), "song_editor");
		QVERIFY(windows().indexOf("mixer") > 0);
		QVERIFY(noticed(due));

		// As the mixer's entry in the View menu does when it is open.
		gui->mixerView()->parentWidget()->hide();
		QVERIFY(!windows().contains("mixer"));
		QVERIFY(!view().contains("mixer"));
		QVERIFY(noticed(due));

		// Nothing changes: nothing is told.
		QVERIFY(!noticed(due));
	}

	void theClipInThePianoRollAndItsSelectedNotes()
	{
		GuiApplication* gui = getGUI();
		auto* clip = dynamic_cast<MidiClip*>(aide::objectOf(m_clip));
		QVERIFY(clip);
		QSignalSpy due(m_surface, &AideSurface::sensorDue);

		// As a double click on the clip does.
		gui->pianoRoll()->setCurrentMidiClip(clip);
		front(gui->pianoRoll());
		QCOMPARE(windows().first(), "piano_roll");
		QJsonObject roll = view().value("piano_roll").toObject();
		QCOMPARE(roll.value("clip").toObject().value("id").toInteger(), m_clip);
		QCOMPARE(roll.value("clip").toObject().value("track").toObject().value("id").toInteger(), m_track);
		QCOMPARE(roll.value("clip").toObject().value("track").toObject().value("name").toString(), "Bass");
		QCOMPARE(roll.value("selected_note_count").toInt(), 0);
		QVERIFY(noticed(due));

		// As a click on the second note does.
		clip->notes().at(1)->setSelected(true);
		roll = view().value("piano_roll").toObject();
		QCOMPARE(roll.value("selected_note_count").toInt(), 1);
		const QJsonObject note = roll.value("selected_notes").toArray().at(0).toObject();
		QCOMPARE(note.value("pos").toInt(), 48);
		QCOMPARE(note.value("key").toInt(), 39);
		QCOMPARE(note.value("len").toInt(), 48);
		QVERIFY(noticed(due));

		clip->notes().at(1)->setSelected(false);
		QCOMPARE(view().value("piano_roll").toObject().value("selected_note_count").toInt(), 0);
		QVERIFY(noticed(due));
	}

	void theClipsSelectedInTheSongEditor()
	{
		GuiApplication* gui = getGUI();
		front(gui->songEditor());
		QSignalSpy due(m_surface, &AideSurface::sensorDue);
		QJsonObject song = view().value("song_editor").toObject();
		QCOMPARE(song.value("selected_clip_count").toInt(), 0);
		QCOMPARE(song.value("bars").toArray().at(0).toInt(), 1);
		QVERIFY(song.value("bars").toArray().at(1).toInt() >= 1);

		ClipView* ours = nullptr;
		for (ClipView* each : gui->songEditor()->m_editor->findChildren<ClipView*>())
		{
			if (each->getClip() && aide::idOf(each->getClip()) == m_clip) { ours = each; }
		}
		QVERIFY(ours);
		// As a click on the clip with the selection tool does.
		ours->setSelected(true);
		song = view().value("song_editor").toObject();
		QCOMPARE(song.value("selected_clip_count").toInt(), 1);
		const QJsonObject clip = song.value("selected_clips").toArray().at(0).toObject();
		QCOMPARE(clip.value("id").toInteger(), m_clip);
		QCOMPARE(clip.value("track").toObject().value("id").toInteger(), m_track);
		QVERIFY(noticed(due));

		ours->setSelected(false);
		QCOMPARE(view().value("song_editor").toObject().value("selected_clip_count").toInt(), 0);
		QVERIFY(noticed(due));
	}

	void theMixerChannelTheUserChose()
	{
		GuiApplication* gui = getGUI();
		actuate("add_mixer_channel", {{"name", "Drums"}});
		const int added = Engine::mixer()->numChannels() - 1;
		QVERIFY(added > 0);
		front(gui->mixerView());
		QSignalSpy due(m_surface, &AideSurface::sensorDue);
		// As a click on the channel's strip does.
		gui->mixerView()->setCurrentMixerChannel(added);
		const QJsonObject channel = view().value("mixer").toObject().value("channel").toObject();
		QCOMPARE(channel.value("index").toInt(), added);
		QCOMPARE(channel.value("name").toString(), "Drums");
		QVERIFY(noticed(due));
	}

	void anInstrumentsOwnWindowNamesItsTrack()
	{
		auto* track = dynamic_cast<InstrumentTrack*>(aide::objectOf(m_track));
		QVERIFY(track);
		InstrumentTrackView* row = nullptr;
		for (TrackView* each : getGUI()->songEditor()->m_editor->trackViews())
		{
			if (each->getTrack() == track) { row = dynamic_cast<InstrumentTrackView*>(each); }
		}
		QVERIFY(row);
		// As a click on the track's name does. This track has no instrument yet, as one the cogent
		// adds without naming a plugin: its window must open all the same.
		front(row->getInstrumentTrackWindow());
		const QJsonObject window = view().value("windows").toArray().at(0).toObject();
		QCOMPARE(window.value("window").toString(), "instrument");
		QCOMPARE(window.value("track").toObject().value("id").toInteger(), m_track);
	}

	void aSensorTurnedOffIsNotWatched()
	{
		QVERIFY(m_surface->configureSensor("view", false));
		QSignalSpy due(m_surface, &AideSurface::sensorDue);
		front(getGUI()->songEditor());
		QVERIFY(!noticed(due));
		QVERIFY(m_surface->configureSensor("view", true));
		QVERIFY(noticed(due));
	}

	void theChatTellsTheUsersMessagesFromTheCogents()
	{
		auto* chat = new AideChatView(m_surface);
		front(chat);
		chat->parentWidget()->resize(380, 300);
		const auto record = [](const QString& role, const QString& text) {
			return QJsonObject{{"kind", "message"}, {"message", QJsonObject{{"role", role}, {"content", text}}}};
		};
		m_surface->takeHistory({{"items", QJsonArray{record("user", "Make the kick a little quieter."),
			record("assistant", "Done: the kick's volume is 70 now, it was 100."), record("user", "Thanks.")}}});

		// Each message is a row of two cells: the one that holds it, and the space beside it.
		auto* shown = chat->findChild<QTextBrowser*>();
		QVERIFY(shown);
		QList<QTextTable*> messages;
		for (QTextFrame* frame : shown->document()->rootFrame()->childFrames())
		{
			if (auto* table = qobject_cast<QTextTable*>(frame)) { messages.append(table); }
		}
		QCOMPARE(messages.size(), 3);
		const auto side = [](QTextTable* message) {
			return message->cellAt(0, 0).firstCursorPosition().block().text().isEmpty() ? 1 : 0;
		};
		const auto colour = [&side](QTextTable* message) {
			return message->cellAt(0, side(message)).format().background().color();
		};
		// The user's on the right and the cogent's on the left, each in a colour of its own.
		QCOMPARE(side(messages.at(0)), 1);
		QCOMPARE(side(messages.at(1)), 0);
		QCOMPARE(side(messages.at(2)), 1);
		QCOMPARE(colour(messages.at(0)), colour(messages.at(2)));
		QVERIFY(colour(messages.at(0)) != colour(messages.at(1)));
		// Neither is the panel's own colour, and the text can be read on both.
		const QColor text = shown->palette().color(QPalette::Text);
		for (QTextTable* message : messages)
		{
			QVERIFY(colour(message) != shown->palette().color(QPalette::Base));
			QVERIFY(std::abs(colour(message).lightness() - text.lightness()) > 90);
		}
		// AIDE_TEST_PICTURES names a directory to save what the panel draws in, to look at.
		if (qEnvironmentVariableIsSet("AIDE_TEST_PICTURES"))
		{
			QTest::qWait(200);
			QVERIFY(chat->parentWidget()->grab().save(qEnvironmentVariable("AIDE_TEST_PICTURES") + "/chat.png"));
		}
		chat->parentWidget()->hide();
	}

	void theValueIsSmall()
	{
		// It is pushed whole each time, so it must stay far below what a push may hold.
		QVERIFY(QJsonDocument(view()).toJson(QJsonDocument::Compact).size() < 8000);
	}
};

int main(int argc, char** argv)
{
	// No window on anybody's screen, and the plugins and data of this build.
	qputenv("QT_QPA_PLATFORM", "offscreen");
	if (!qEnvironmentVariableIsSet("LMMS_PLUGIN_DIR")) { qputenv("LMMS_PLUGIN_DIR", AIDE_TEST_PLUGIN_DIR); }
	if (!qEnvironmentVariableIsSet("LMMS_DATA_DIR")) { qputenv("LMMS_DATA_DIR", AIDE_TEST_DATA_DIR); }
	QApplication app(argc, argv);
	AideViewTest test;
	return QTest::qExec(&test, argc, argv);
}

#include "AideViewTest.moc"
