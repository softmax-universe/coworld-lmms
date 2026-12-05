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
#include <QLabel>
#include <QLineEdit>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTextTable>
#include <QtTest>

#include "AideChatView.h"
#include "AideDescribe.h"
#include "AideTestCogent.h"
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
// that is not one. The window makes its AIDE surface as it does for a user,
// and that surface connects to a cogent that lives in this test
// (AideTestCogent.h). The user's part is played through the window's own
// classes, as its menus, clicks and drags do; the cogent's part is asked and
// seen as a cogent asks and sees it.
class AideViewTest : public QObject
{
	Q_OBJECT
private:
	AideTestCogent* m_cogent = nullptr;
	QTemporaryDir m_home;
	qint64 m_track = 0, m_clip = 0;
	qsizetype m_pushes = 0;

	QJsonObject view() { return aide::describeView(); }

	QStringList windows()
	{
		QStringList kinds;
		for (const auto& window : view().value("windows").toArray())
		{
			kinds.append(window.toObject().value("window").toString());
		}
		return kinds;
	}

	// True when the cogent is pushed the view as it is now, within the sensor's next looks, and had not
	// been pushed it since the last call.
	bool noticed()
	{
		const bool pushed = QTest::qWaitFor([this] { return m_cogent->senses("view").size() > m_pushes; }, 1000);
		// Until it rests: a window that comes to the front may take two looks to settle.
		QTest::qWait(600);
		m_pushes = m_cogent->senses("view").size();
		return pushed && m_cogent->newest("view") == view();
	}

	QJsonObject actuate(const QString& actuator, const QJsonObject& args)
	{
		const QJsonObject answer = m_cogent->act(actuator, args);
		if (!answer.contains("result")) { qWarning() << actuator << answer; }
		return answer.value("result").toObject().value("result").toObject();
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

		// Before the window: where its surface connects is read when it is made.
		qunsetenv("LMMS_AIDE");
		m_cogent = new AideTestCogent;
		NotePlayHandleManager::init();
		new GuiApplication();
		// The silent devices, by the names LMMS knows them by: under any other it opens the default one.
		QCOMPARE(Engine::audioEngine()->audioDevName(), AudioDummy::name());
		Engine::getSong()->createNewProject();
		Engine::projectJournal()->setJournalling(true);
		QVERIFY(m_cogent->greeted());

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
		const QStringList names = m_cogent->registered("sensors");
		QCOMPARE(names, (QStringList{"project", "transport", "user_action", "levels", "library", "audio", "view"}));
		QCOMPARE(m_cogent->registration("sensors", "view").value("subscribe").toObject(),
			(QJsonObject{{"reports", "state"}, {"min_interval_ms", 250}}));
		QVERIFY(!m_cogent->registration("sensors", "view").contains("pull"));
		QCOMPARE(m_cogent->registered("actuators").size(), 27);

		// Subscribed to, it is pushed at once as it is.
		QVERIFY(m_cogent->subscribe("view").contains("result"));
		QVERIFY(noticed());
		QCOMPARE(m_cogent->senses("view").first().value("seq").toInt(), 1);
	}

	void theOpenWindowsAreListedFrontFirst()
	{
		GuiApplication* gui = getGUI();
		// A new project opens on the song editor, with the three editors below closed.
		QVERIFY2(windows().contains("song_editor"), qPrintable(windows().join(", ")));
		QVERIFY(!windows().contains("piano_roll"));
		QVERIFY(!view().contains("piano_roll"));

		front(gui->mixerView());
		QCOMPARE(windows().first(), "mixer");
		QVERIFY(noticed());

		front(gui->songEditor());
		QCOMPARE(windows().first(), "song_editor");
		QVERIFY(windows().indexOf("mixer") > 0);
		QVERIFY(noticed());

		// As the mixer's entry in the View menu does when it is open.
		gui->mixerView()->parentWidget()->hide();
		QVERIFY(!windows().contains("mixer"));
		QVERIFY(!view().contains("mixer"));
		QVERIFY(noticed());

		// Nothing changes: nothing is told.
		QVERIFY(!noticed());
	}

	void theClipInThePianoRollAndItsSelectedNotes()
	{
		GuiApplication* gui = getGUI();
		auto* clip = dynamic_cast<MidiClip*>(aide::objectOf(m_clip));
		QVERIFY(clip);

		// As a double click on the clip does.
		gui->pianoRoll()->setCurrentMidiClip(clip);
		front(gui->pianoRoll());
		QCOMPARE(windows().first(), "piano_roll");
		QJsonObject roll = view().value("piano_roll").toObject();
		QCOMPARE(roll.value("clip").toObject().value("id").toInteger(), m_clip);
		QCOMPARE(roll.value("clip").toObject().value("track").toObject().value("id").toInteger(), m_track);
		QCOMPARE(roll.value("clip").toObject().value("track").toObject().value("name").toString(), "Bass");
		QCOMPARE(roll.value("selected_note_count").toInt(), 0);
		QVERIFY(noticed());

		// As a click on the second note does.
		clip->notes().at(1)->setSelected(true);
		roll = view().value("piano_roll").toObject();
		QCOMPARE(roll.value("selected_note_count").toInt(), 1);
		const QJsonObject note = roll.value("selected_notes").toArray().at(0).toObject();
		QCOMPARE(note.value("pos").toInt(), 48);
		QCOMPARE(note.value("key").toInt(), 39);
		QCOMPARE(note.value("len").toInt(), 48);
		QVERIFY(noticed());

		clip->notes().at(1)->setSelected(false);
		QCOMPARE(view().value("piano_roll").toObject().value("selected_note_count").toInt(), 0);
		QVERIFY(noticed());
	}

	void theClipsSelectedInTheSongEditor()
	{
		GuiApplication* gui = getGUI();
		front(gui->songEditor());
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
		QVERIFY(noticed());

		ours->setSelected(false);
		QCOMPARE(view().value("song_editor").toObject().value("selected_clip_count").toInt(), 0);
		QVERIFY(noticed());
	}

	void theMixerChannelTheUserChose()
	{
		GuiApplication* gui = getGUI();
		actuate("add_mixer_channel", {{"name", "Drums"}});
		const int added = Engine::mixer()->numChannels() - 1;
		QVERIFY(added > 0);
		front(gui->mixerView());
		// As a click on the channel's strip does.
		gui->mixerView()->setCurrentMixerChannel(added);
		const QJsonObject channel = view().value("mixer").toObject().value("channel").toObject();
		QCOMPARE(channel.value("index").toInt(), added);
		QCOMPARE(channel.value("name").toString(), "Drums");
		QVERIFY(noticed());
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

	void aViewTheCogentDoesNotWatchIsNotPushed()
	{
		QVERIFY(m_cogent->unsubscribe("view").contains("result"));
		front(getGUI()->songEditor());
		QVERIFY(!noticed());
		// Subscribed to again, it is pushed as it is now, counted from 1.
		QVERIFY(m_cogent->subscribe("view").contains("result"));
		QVERIFY(noticed());
		QCOMPARE(m_cogent->senses("view").last().value("seq").toInt(), 1);
		QCOMPARE(m_cogent->newest("view").value("windows").toArray().at(0).toObject().value("window").toString(), "song_editor");
	}

	void theChatWindowShowsTheThread()
	{
		AideChatView* chat = getGUI()->getAideChatView();
		QVERIFY(chat);
		auto* messages = chat->findChild<QTextBrowser*>();
		auto* input = chat->findChild<QLineEdit*>();
		auto* status = chat->findChild<QLabel*>();
		auto* stop = chat->findChild<QPushButton*>();
		QVERIFY(messages && input && status && stop);
		front(chat);
		QCOMPARE(windows().first(), "cogent_chat");
		QCOMPARE(status->text(), "Connected to your cogent.");
		QVERIFY(stop->isHidden());

		// As the user does: types, and presses Return.
		input->setFocus();
		QTest::keyClicks(input, "Make the bass louder");
		QTest::keyClick(input, Qt::Key_Return);
		QVERIFY(input->text().isEmpty());
		QVERIFY(QTest::qWaitFor([&] { return m_cogent->messages().size() == 1; }, 3000));
		QCOMPARE(m_cogent->messages().last().toObject().value("text").toString(), "Make the bass louder");
		// Shown as the user's once the cogent has it, and not as something still on its way.
		QVERIFY(QTest::qWaitFor([&] { return messages->toPlainText().contains("Make the bass louder")
			&& !messages->toPlainText().contains("Sending"); }, 3000));

		// The cogent works, says what it is doing, and can be stopped.
		m_cogent->notify("chat.state", {{"thread", "thread_test"}, {"busy", true}, {"activity", "Listening to the bass"}});
		QVERIFY(QTest::qWaitFor([&] { return status->text() == "Listening to the bass"; }, 3000));
		QVERIFY(!stop->isHidden());
		m_cogent->say("By how much?", true);
		m_cogent->notify("chat.state", {{"thread", "thread_test"}, {"busy", false}});
		QVERIFY(QTest::qWaitFor([&] { return messages->toPlainText().contains("By how much?"); }, 3000));
		QVERIFY(messages->toPlainText().indexOf("By how much?") > messages->toPlainText().indexOf("Make the bass louder"));
		QVERIFY(stop->isHidden());
		// A question: the next message is the answer.
		QCOMPARE(input->placeholderText(), "Answer your cogent...");
		QTest::keyClicks(input, "A little");
		QTest::keyClick(input, Qt::Key_Return);
		QVERIFY(QTest::qWaitFor([&] { return m_cogent->messages().size() == 3; }, 3000));
		QVERIFY(QTest::qWaitFor([&] { return input->placeholderText() == "Write to your cogent..."; }, 3000));

		// Each message is a row of two cells: the one that holds it, and the space beside it.
		QList<QTextTable*> rows;
		for (QTextFrame* frame : messages->document()->rootFrame()->childFrames())
		{
			if (auto* table = qobject_cast<QTextTable*>(frame)) { rows.append(table); }
		}
		QCOMPARE(rows.size(), 3);
		const auto side = [](QTextTable* row) {
			return row->cellAt(0, 0).firstCursorPosition().block().text().isEmpty() ? 1 : 0;
		};
		const auto colour = [&side](QTextTable* row) { return row->cellAt(0, side(row)).format().background().color(); };
		// The user's on the right and the cogent's on the left, each in a colour of its own.
		QCOMPARE(side(rows.at(0)), 1);
		QCOMPARE(side(rows.at(1)), 0);
		QCOMPARE(side(rows.at(2)), 1);
		QCOMPARE(colour(rows.at(0)), colour(rows.at(2)));
		QVERIFY(colour(rows.at(0)) != colour(rows.at(1)));
		// Neither is the panel's own colour, and the text can be read on both.
		const QColor text = messages->palette().color(QPalette::Text);
		for (QTextTable* row : rows)
		{
			QVERIFY(colour(row) != messages->palette().color(QPalette::Base));
			QVERIFY(std::abs(colour(row).lightness() - text.lightness()) > 90);
		}
	}

	void theValueIsSmall()
	{
		// It is pushed whole each time, so it must stay far below what a frame may hold.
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
