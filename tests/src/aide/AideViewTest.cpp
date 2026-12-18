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

#include <QListWidget>
#include <QTabWidget>
#include <QTimer>
#include <QProgressDialog>
#include <QApplication>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QToolButton>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QPushButton>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTextTable>
#include <QtTest>

#include "AideSurface.h"
#include "AideSessionView.h"
#include "AideSession.h"
#include "AideChatView.h"
#include "AideDescribe.h"
#include "AideTestCogent.h"
#include "AudioDummy.h"
#include "AudioEngine.h"
#include "AutomationEditor.h"
#include "ClipView.h"
#include "ConfigManager.h"
#include "Effect.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "InstrumentTrack.h"
#include "InstrumentTrackView.h"
#include "InstrumentTrackWindow.h"
#include "MainWindow.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "MixerView.h"
#include "ModelView.h"
#include "Note.h"
#include "NotePlayHandle.h"
#include "PatternEditor.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "PianoRoll.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "SongEditor.h"
#include "SubWindow.h"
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
	// A push comes within a second on a machine that is free, and the wait ends when it comes: the longer
	// wait is for a machine that is busy. To see that nothing is pushed, a second is waited.
	bool noticed(int withinMs = 10000)
	{
		const bool pushed = QTest::qWaitFor([this] { return m_cogent->senses("view").size() > m_pushes; }, withinMs);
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

	// The knob, fader or button on the screen that sets a control: the one in the window in front, where
	// several windows have one.
	static QWidget* drawn(const Model* model)
	{
		const QMdiSubWindow* inFront = getGUI()->mainWindow()->workspace()->activeSubWindow();
		QWidget* other = nullptr;
		for (QWidget* each : QApplication::allWidgets())
		{
			const auto* view = dynamic_cast<ModelView*>(each);
			if (!view || view->model() != model || !each->isVisible()) { continue; }
			if (inFront && inFront->isAncestorOf(each)) { return each; }
			other = each;
		}
		return other;
	}

	// The marks the cogent has on the screen.
	static QList<QWidget*> marks()
	{
		QList<QWidget*> shown;
		for (QWidget* each : getGUI()->mainWindow()->findChildren<QWidget*>("aide_mark"))
		{
			if (each->isVisible()) { shown.append(each); }
		}
		return shown;
	}

	static bool marked(QWidget* widget)
	{
		QWidget* main = getGUI()->mainWindow();
		// As much of it as its window shows.
		const QRect shown = widget->visibleRegion().boundingRect();
		const QRect where(widget->mapTo(main, shown.topLeft()), shown.size());
		for (const QWidget* mark : marks())
		{
			if (mark->geometry().contains(where)) { return true; }
		}
		return false;
	}

	QJsonObject newestAttention() { return view().value("attention").toArray().at(0).toObject(); }

	// With AIDE_TEST_PICTURES naming a directory, what LMMS's window shows is kept there to be looked at.
	static void picture(const QString& name)
	{
		const QString directory = qEnvironmentVariable("AIDE_TEST_PICTURES");
		if (!directory.isEmpty()) { QVERIFY(getGUI()->mainWindow()->grab().save(QDir(directory).filePath(name))); }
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
		// As main() does, once the first project is there.
		getGUI()->connectCogent();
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
		QCOMPARE(names, (QStringList{"project", "transport", "user_action", "levels", "library", "audio", "view", "interface",
			"session", "session_chat", "project_file"}));
		QCOMPARE(m_cogent->registration("sensors", "view").value("subscribe").toObject(),
			(QJsonObject{{"reports", "state"}, {"min_interval_ms", 250}}));
		QVERIFY(!m_cogent->registration("sensors", "view").contains("pull"));
		QVERIFY(!m_cogent->registration("sensors", "interface").contains("subscribe"));
		// What the engine has, and what only a window can do: show, point_at, stop_pointing.
		// And the session's two.
		QCOMPARE(m_cogent->registered("actuators").size(), 35);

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
		QVERIFY(!noticed(1000));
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

	void whatTheUserPointsAtAndClicksIsTold()
	{
		GuiApplication* gui = getGUI();
		auto* track = dynamic_cast<InstrumentTrack*>(aide::objectOf(m_track));
		QVERIFY(track);
		front(gui->songEditor());
		QVERIFY(view().value("song_editor").toObject().value("tools").toArray().size() >= 1);
		QWidget* knob = drawn(track->volumeModel());
		QVERIFY(knob);

		// The pointer comes to rest on the track's volume knob.
		QCursor::setPos(knob->mapToGlobal(knob->rect().center()));
		const qint64 volume = track->volumeModel()->id();
		QVERIFY2(QTest::qWaitFor([&] { return newestAttention().value("control").toObject().value("id").toInteger() == volume; }, 2000),
			QJsonDocument(view()).toJson().constData());
		const QJsonObject pointer = view().value("pointer").toObject();
		QCOMPARE(pointer.value("control").toObject().value("id").toInteger(), volume);
		QCOMPARE(pointer.value("control").toObject().value("of").toObject().value("name").toString(), "Bass");
		QCOMPARE(pointer.value("window").toString(), "song_editor");
		QCOMPARE(pointer.value("track").toObject().value("id").toInteger(), m_track);
		QVERIFY(!pointer.value("part").toString().isEmpty());
		// The value is the project's to tell: what is pointed at stays the same thing while it is turned.
		QVERIFY(!pointer.value("control").toObject().contains("value"));
		// And a tool tip is only told of a thing nothing else names.
		QVERIFY(!pointer.contains("tip"));
		QCOMPARE(newestAttention().value("how").toString(), "pointed_at");
		QVERIFY(noticed());

		// A click on a tool of the piano roll: the tool is told, and is the one in hand.
		front(gui->pianoRoll());
		QToolButton* eraser = nullptr;
		for (QToolButton* each : gui->pianoRoll()->findChildren<QToolButton*>())
		{
			if (each->defaultAction() && each->defaultAction()->text().startsWith("Erase mode")) { eraser = each; }
		}
		QVERIFY(eraser);
		QCursor::setPos(eraser->mapToGlobal(eraser->rect().center()));
		QTest::mouseClick(eraser, Qt::LeftButton);
		QJsonObject newest = newestAttention();
		QCOMPARE(newest.value("how").toString(), "clicked");
		QVERIFY2(newest.value("tool").toString().startsWith("Erase mode"), qPrintable(newest.value("tool").toString()));
		QCOMPARE(newest.value("window").toString(), "piano_roll");
		// The pointer rests on what was clicked: it stays clicked.
		QTest::qWait(900);
		QCOMPARE(newestAttention().value("how").toString(), "clicked");
		const QJsonArray tools = view().value("piano_roll").toObject().value("tools").toArray();
		QVERIFY(tools.contains(newest.value("tool")));
		// The knob is the one before it, and stands there once.
		int knobs = 0, erasers = 0;
		for (const auto each : view().value("attention").toArray())
		{
			knobs += each.toObject().value("control").toObject().value("id").toInteger() == volume;
			erasers += each.toObject().value("tool") == newest.value("tool");
		}
		QCOMPARE(knobs, 1);
		QCOMPARE(erasers, 1);
		if (qEnvironmentVariableIsSet("AIDE_TEST_PICTURES")) { qInfo().noquote() << QJsonDocument(view()).toJson(); }
		QVERIFY(noticed());

		// A menu that is open, with what it holds.
		QMenu* edit = nullptr;
		for (QAction* each : gui->mainWindow()->menuBar()->actions())
		{
			if (each->text().remove('&') == "Edit") { edit = each->menu(); }
		}
		QVERIFY(edit);
		edit->popup(gui->mainWindow()->mapToGlobal(QPoint(40, 40)));
		QVERIFY(QTest::qWaitFor([&] { return newestAttention().value("how").toString() == "opened"; }, 2000));
		QCOMPARE(newestAttention().value("menu").toObject().value("menu").toString(), "Edit");
		QVERIFY(newestAttention().value("menu").toObject().value("items").toArray().contains("Undo"));
		edit->close();

		// In the chat window the user points at nothing, and what they looked at before stays.
		AideChatView* chat = gui->getAideChatView();
		front(chat);
		QCursor::setPos(chat->mapToGlobal(chat->rect().center()));
		QVERIFY(QTest::qWaitFor([&] { return !view().contains("pointer"); }, 2000));
		const QJsonArray before = view().value("attention").toArray();
		QTest::qWait(700);
		QCOMPARE(newestAttention().value("how").toString(), "opened");
		QCOMPARE(view().value("attention").toArray(), before);
		chat->parentWidget()->hide();
	}

	void theCogentShowsTheUserThings()
	{
		GuiApplication* gui = getGUI();
		gui->pianoRoll()->parentWidget()->hide();
		gui->mixerView()->parentWidget()->hide();
		QVERIFY(!windows().contains("mixer"));

		QJsonObject shown = actuate("show", {{"window", "mixer"}}).value("showing").toObject();
		QCOMPARE(shown.value("window").toString(), "mixer");
		QCOMPARE(windows().first(), "mixer");

		// A clip is opened where its notes are.
		gui->pianoRoll()->setCurrentMidiClip(nullptr);
		shown = actuate("show", {{"id", m_clip}}).value("showing").toObject();
		QCOMPARE(shown.value("window").toString(), "piano_roll");
		QCOMPARE(windows().first(), "piano_roll");
		QCOMPARE(view().value("piano_roll").toObject().value("clip").toObject().value("id").toInteger(), m_clip);

		// A track, in its instrument's own window.
		shown = actuate("show", {{"id", m_track}}).value("showing").toObject();
		QCOMPARE(shown.value("window").toString(), "instrument");
		QCOMPARE(shown.value("track").toObject().value("id").toInteger(), m_track);
		QCOMPARE(windows().first(), "instrument");

		// A mixer channel is chosen in the mixer.
		const QJsonObject added = actuate("add_mixer_channel", {{"name", "Drums"}});
		const int channel = added.value("index").toInt();
		QVERIFY(channel > 0);
		shown = actuate("show", {{"mixer_channel", channel}}).value("showing").toObject();
		QCOMPARE(shown.value("mixer_channel").toObject().value("index").toInt(), channel);
		QCOMPARE(windows().first(), "mixer");
		QCOMPARE(view().value("mixer").toObject().value("channel").toObject().value("index").toInt(), channel);

		// Nothing in the project changed for it, and nothing the user selected.
		QCOMPARE(view().value("song_editor").toObject().value("selected_clip_count").toInt(), 0);

		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("show", {})), "invalid");
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("show", {{"window", "kitchen"}})), "invalid");
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("show", {{"id", 1}})), "invalid");
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("show", {{"id", m_track}, {"window", "mixer"}})), "invalid");
	}

	void theCogentPointsAtThings()
	{
		GuiApplication* gui = getGUI();
		auto* track = dynamic_cast<InstrumentTrack*>(aide::objectOf(m_track));
		QVERIFY(track);
		QVERIFY(marks().isEmpty());

		// A control: a ring around its knob, with a few words beside it.
		QJsonObject pointed = actuate("point_at", {{"id", double(track->panningModel()->id())},
			{"label", "Panning: left or right"}, {"seconds", 2}});
		QCOMPARE(pointed.value("pointing_at").toObject().value("control").toObject().value("id").toInteger(), qint64(track->panningModel()->id()));
		QCOMPARE(pointed.value("on_screen").toBool(), true);
		QWidget* knob = drawn(track->panningModel());
		QVERIFY(knob);
		QTest::qWait(100);
		QCOMPARE(marks().size(), 1);
		QVERIFY(marked(knob));
		// The words make the mark larger than the knob it rings.
		QVERIFY(marks().first()->width() > knob->width() + 60);
		// The user works through the mark: under the pointer is still the knob.
		QCOMPARE(QApplication::widgetAt(knob->mapToGlobal(knob->rect().center())), knob);
		picture("point-at-control.png");
		// It goes when its time is up.
		QVERIFY(QTest::qWaitFor([&] { return marks().isEmpty(); }, 4000));

		// A tool of a window that is closed: the window is opened, and the tool marked.
		gui->pianoRoll()->parentWidget()->hide();
		pointed = actuate("point_at", {{"window", "piano_roll"}, {"tool", "erase"}, {"label", "The eraser"}});
		QVERIFY(pointed.value("pointing_at").toObject().value("tool").toString().startsWith("Erase mode"));
		QCOMPARE(pointed.value("pointing_at").toObject().value("window").toString(), "piano_roll");
		QCOMPARE(windows().first(), "piano_roll");
		QTest::qWait(100);
		QCOMPARE(marks().size(), 1);
		picture("point-at-tool.png");

		// A second mark replaces the first, unless they are said to belong together.
		pointed = actuate("point_at", {{"mixer_channel", 0}, {"label", "The master channel"}});
		QCOMPARE(pointed.value("pointing_at").toObject().value("mixer_channel").toObject().value("index").toInt(), 0);
		QCOMPARE(windows().first(), "mixer");
		QTest::qWait(100);
		QCOMPARE(marks().size(), 1);
		QVERIFY(marked(gui->mixerView()->channelView(0)));
		actuate("point_at", {{"id", m_track}, {"label", "The bass track"}, {"with_the_others", true}});
		actuate("point_at", {{"id", m_clip}, {"with_the_others", true}});
		actuate("point_at", {{"window", "song_editor"}, {"with_the_others", true}});
		QTest::qWait(100);
		QVERIFY(marks().size() >= 3);
		picture("point-at-several.png");
		QCOMPARE(actuate("stop_pointing", {}).value("removed").toInt(), 4);
		QVERIFY(marks().isEmpty());

		// An instrument's own knob, in a window that is not open yet: the window is opened, and the knob marked.
		const QJsonObject synth = actuate("add_track", {{"type", "instrument"}, {"name", "Synth"}, {"instrument", "tripleoscillator"}});
		qint64 waveShape = 0;
		for (const QJsonValue each : m_cogent->pull("project", {{"track", synth.value("id")}, {"detail", "no_notes"}})
			.value("result").toObject().value("value").toObject().value("controls").toArray())
		{
			if (each.toObject().value("name") == "Instrument > Osc 1 wave shape") { waveShape = each.toObject().value("id").toInteger(); }
		}
		QVERIFY2(waveShape != 0, "The TripleOscillator's Osc 1 wave shape is not among the track's controls.");
		pointed = actuate("point_at", {{"id", double(waveShape)}, {"label", "Osc 1 wave shape"}});
		QVERIFY2(pointed.value("pointing_at").toObject().contains("control"), qPrintable(QJsonDocument(pointed).toJson()));
		QCOMPARE(windows().first(), "instrument");
		actuate("stop_pointing", {});
		actuate("remove_track", {{"id", synth.value("id")}});

		// The parts of the song editor's timeline: the loop's markers, and the loop is described in `interface`.
		pointed = actuate("point_at", {{"part", "loop_start"}, {"label", "Loop start"}});
		QCOMPARE(pointed.value("pointing_at").toObject().value("window").toString(), "song_editor");
		QTest::qWait(100);
		QCOMPARE(marks().size(), 1);
		const QJsonObject song = m_cogent->pull("interface", {{"window", "song_editor"}}).value("result").toObject().value("value").toObject();
		QVERIFY2(song.value("timeline").toObject().value("loop").toObject().contains("enabled"), qPrintable(QJsonDocument(song).toJson()));
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("point_at", {{"part", "kitchen"}})), "invalid");
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("point_at", {{"window", "mixer"}, {"part", "loop"}})), "invalid");
		actuate("stop_pointing", {});

		// LMMS's own toolbar, and its menus where they are in its window.
		pointed = actuate("point_at", {{"tool", "Song Editor"}});
		QVERIFY2(pointed.value("pointing_at").toObject().value("tool").toString().contains("Song Editor", Qt::CaseInsensitive),
			qPrintable(QJsonDocument(pointed).toJson()));
		const QJsonObject menu = m_cogent->act("point_at", {{"menu", "Edit > Undo"}, {"label", "Edit > Undo"}});
		if (gui->mainWindow()->menuBar()->isNativeMenuBar()) { QCOMPARE(AideTestCogent::kindOf(menu), "failed"); }
		else { QCOMPARE(menu.value("result").toObject().value("result").toObject().value("pointing_at").toObject().value("menu").toObject().value("menu").toString(), "Edit"); }
		actuate("stop_pointing", {});

		// A mark is hidden while another window lies over what it marks, and is back when that is in front again.
		front(gui->songEditor());
		actuate("point_at", {{"id", double(track->panningModel()->id())}, {"seconds", 30}});
		QTest::qWait(100);
		QCOMPARE(marks().size(), 1);
		QWidget* mixerFrame = gui->mixerView()->parentWidget();
		const QRect lay = mixerFrame->geometry();
		mixerFrame->setGeometry(gui->songEditor()->parentWidget()->geometry());
		front(gui->mixerView());
		QVERIFY(QTest::qWaitFor([&] { return marks().isEmpty(); }, 1000));
		front(gui->songEditor());
		QVERIFY(QTest::qWaitFor([&] { return marks().size() == 1; }, 1000));
		mixerFrame->setGeometry(lay);
		actuate("stop_pointing", {});

		// An effect's mix is in the rack of its mixer channel: the channel is chosen for it.
		const int channel = actuate("add_mixer_channel", {{"name", "Echo"}}).value("index").toInt();
		QVERIFY(channel > 0);
		const QJsonObject added = actuate("add_effect", {{"effect", "amplifier"}, {"mixer_channel", channel}});
		auto* effect = dynamic_cast<Effect*>(aide::objectOf(added.value("id")));
		QVERIFY(effect);
		FloatModel* mix = nullptr;
		for (auto* each : effect->findChildren<FloatModel*>(QString(), Qt::FindDirectChildrenOnly))
		{
			if (each->displayName() == "Wet/Dry mix") { mix = each; }
		}
		QVERIFY(mix);
		gui->mixerView()->setCurrentMixerChannel(0);
		gui->mixerView()->parentWidget()->hide();
		pointed = actuate("point_at", {{"id", double(mix->id())}, {"label", "How much of the effect is heard"}});
		QCOMPARE(pointed.value("pointing_at").toObject().value("control").toObject().value("id").toInteger(), qint64(mix->id()));
		QCOMPARE(pointed.value("on_screen").toBool(), true);
		QCOMPARE(view().value("mixer").toObject().value("channel").toObject().value("index").toInt(), channel);
		QCOMPARE(windows().first(), "mixer");
		picture("point-at-effect-mix.png");
		actuate("stop_pointing", {});

		// A window the user pulled out of LMMS's own is shown and marked where it is.
		auto* frame = qobject_cast<SubWindow*>(gui->pianoRoll()->parentWidget());
		QVERIFY(frame);
		frame->detach();
		if (frame->isDetached())
		{
			gui->pianoRoll()->hide();
			actuate("show", {{"window", "piano_roll"}});
			QVERIFY(gui->pianoRoll()->isVisible());
			QVERIFY(frame->isHidden());
			pointed = actuate("point_at", {{"window", "piano_roll"}});
			QCOMPARE(pointed.value("on_screen").toBool(), true);
			pointed = actuate("point_at", {{"window", "piano_roll"}, {"tool", "erase"}});
			QCOMPARE(pointed.value("on_screen").toBool(), true);
			actuate("stop_pointing", {});
			frame->attach();
			QVERIFY(!frame->isDetached());
		}

		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("point_at", {})), "invalid");
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("point_at", {{"window", "piano_roll"}, {"tool", ""}})), "invalid");
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("point_at", {{"window", "piano_roll"}, {"tool", 3}})), "invalid");
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("point_at", {{"id", m_track}, {"mixer_channel", 0}})), "invalid");
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("point_at", {{"window", "piano_roll"}, {"tool", "teleporter"}})), "invalid");
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("point_at", {{"menu", "Kitchen"}})), "invalid");
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("point_at", {{"id", m_track}, {"seconds", 900}})), "invalid");
		QVERIFY(marks().isEmpty());
	}

	void theInterfaceNamesTheToolsAndTheMenus()
	{
		QJsonObject answer = m_cogent->pull("interface");
		const QJsonObject all = answer.value("result").toObject().value("value").toObject();
		QStringList windows, menus;
		QJsonObject roll;
		for (const auto each : all.value("windows").toArray())
		{
			windows.append(each.toObject().value("window").toString());
			if (windows.last() == "piano_roll") { roll = each.toObject(); }
		}
		for (const auto each : all.value("menus").toArray()) { menus.append(each.toObject().value("menu").toString()); }
		QVERIFY(windows.contains("main") && windows.contains("song_editor") && windows.contains("mixer"));
		QVERIFY2(menus.contains("File") && menus.contains("Edit"), qPrintable(menus.join(", ")));
		QStringList tools;
		for (const auto each : roll.value("tools").toArray()) { tools.append(each.toObject().value("tool").toString()); }
		QVERIFY2(tools.filter("Draw mode").size() == 1 && tools.filter("Erase mode").size() == 1, qPrintable(tools.join(", ")));
		QJsonObject song;
		for (const auto each : all.value("windows").toArray()) { if (each.toObject().value("window") == "song_editor") { song = each.toObject(); } }
		QStringList songTools;
		for (const auto each : song.value("tools").toArray()) { songTools.append(each.toObject().value("tool").toString()); }
		QVERIFY2(songTools.filter("Loop points").size() == 1, qPrintable(songTools.join(", ")));
		QVERIFY(QJsonDocument(all).toJson(QJsonDocument::Compact).size() < 60000);

		answer = m_cogent->pull("interface", {{"window", "piano_roll"}});
		QCOMPARE(answer.value("result").toObject().value("value").toObject().value("tools"), roll.value("tools"));
		QCOMPARE(AideTestCogent::kindOf(m_cogent->pull("interface", {{"window", "kitchen"}})), "invalid");
	}

	void aViewTheCogentDoesNotWatchIsNotPushed()
	{
		QVERIFY(m_cogent->unsubscribe("view").contains("result"));
		m_pushes = m_cogent->senses("view").size();
		front(getGUI()->songEditor());
		QVERIFY(!noticed(1000));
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
		// With it goes what the user had in front of them as they sent it.
		QCOMPARE(m_cogent->contexts().last().value("windows").toArray().at(0).toObject().value("window").toString(), "cogent_chat");
		QVERIFY(!m_cogent->contexts().last().value("attention").toArray().isEmpty());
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

	// A thread of short and long messages is not always laid out to its end by the time it is drawn, and
	// the bar's length is then still the one before: a new message must not be left below what is shown.
	void theChatStaysWhereTheReaderIs()
	{
		AideChatView* chat = getGUI()->getAideChatView();
		auto* messages = chat->findChild<QTextBrowser*>();
		auto* input = chat->findChild<QLineEdit*>();
		QScrollBar* bar = messages->verticalScrollBar();
		front(chat);
		// Wide enough that Qt has not laid a new message out by the time it is drawn.
		chat->parentWidget()->resize(520, 420);
		const auto said = [&](const QString& text, int within = 5000) {
			m_cogent->say(text);
			if (!QTest::qWaitFor([&] { return messages->toPlainText().contains(text); }, within)) { return false; }
			// Until the whole thread is laid out and the bar has its length.
			QTest::qWait(400);
			return true;
		};
		const QString sentence = "The countermelody is back up an octave, with the same notes and rhythm. ";
		const auto text = [&sentence](int i) { return QString("Message %1. ").arg(i) + sentence.repeated(i % 2 ? 0 : 12); };
		for (int i = 0; i < 60; ++i) { m_cogent->say(text(i)); }
		// The thread is drawn whole for each of them: seconds of work, and many more on a busy machine.
		QVERIFY(said("The last of the long ones.", 60000));
		QVERIFY(bar->maximum() > 10 * messages->viewport()->height());
		QCOMPARE(bar->value(), bar->maximum());

		// At the end, the reader stays at the end as the thread grows, one message at a time.
		int length = bar->maximum();
		for (int i = 60; i < 72; ++i)
		{
			QVERIFY(said(text(i)));
			QVERIFY(bar->maximum() > length);
			QCOMPARE(bar->value(), bar->maximum());
			length = bar->maximum();
		}
		// Their own message as well, while it is on its way and once the cogent has it.
		const auto sent = [&](const QString& text) {
			QTest::keyClicks(input, text);
			QTest::keyClick(input, Qt::Key_Return);
			if (!QTest::qWaitFor([&] { return messages->toPlainText().contains(text)
				&& !messages->toPlainText().contains("Sending"); }, 3000)) { return false; }
			QTest::qWait(400);
			return true;
		};
		QVERIFY(sent("A bit softer"));
		QVERIFY(bar->maximum() > length);
		QCOMPARE(bar->value(), bar->maximum());
		// What the cogent is doing changes nothing in the thread.
		m_cogent->notify("chat.state", {{"thread", "thread_test"}, {"busy", true}, {"activity", "Thinking"}});
		m_cogent->notify("chat.state", {{"thread", "thread_test"}, {"busy", false}});
		QTest::qWait(400);
		QCOMPARE(bar->value(), bar->maximum());

		// Scrolled back to read something, the reader is left there.
		const int place = bar->maximum() / 3;
		bar->setValue(place);
		length = bar->maximum();
		QVERIFY(said("A new one, while the reader is further back."));
		QVERIFY(bar->maximum() > length);
		QCOMPARE(bar->value(), place);

		// Their own message brings them to the end again.
		QVERIFY(sent("Thanks"));
		QCOMPARE(bar->value(), bar->maximum());
		chat->parentWidget()->hide();
	}

	void theValueIsSmall()
	{
		// It is pushed whole each time, so it must stay far below what a frame may hold.
		QVERIFY(QJsonDocument(view()).toJson(QJsonDocument::Compact).size() < 8000);
	}

	// The patterns as the pattern editor numbers them: each one a track of the song that is alive.
	static bool patternsAreWhole()
	{
		const auto& tracks = Engine::getSong()->tracks();
		for (int pattern = 0; pattern < Engine::patternStore()->numOfPatterns(); ++pattern)
		{
			Track* track = PatternTrack::findPatternTrack(pattern);
			if (!track || std::find(tracks.begin(), tracks.end(), track) == tracks.end()) { return false; }
		}
		return true;
	}

	// A row of the song editor and of the pattern editor for each track, and for nothing else.
	static bool rowsAreTheTracks()
	{
		QApplication::sendPostedEvents();
		QApplication::processEvents();
		const auto same = [](TrackContainerView* rows, TrackContainer* container) {
			if (rows->trackViews().size() != qsizetype(container->tracks().size())) { return false; }
			for (TrackView* row : rows->trackViews())
			{
				const auto& tracks = container->tracks();
				if (std::find(tracks.begin(), tracks.end(), row->getTrack()) == tracks.end()) { return false; }
			}
			return true;
		};
		return same(getGUI()->songEditor()->m_editor, Engine::getSong())
			&& same(getGUI()->patternEditor()->m_editor, Engine::patternStore());
	}

	// The last tests: they undo.

	// Undo after the cogent adds, copies and removes tracks. It once put the whole song back as it was
	// before, by clearing it and making every track again: the patterns lost their steps, and LMMS
	// crashed in the pattern editor's list of patterns.
	void undoAfterTheCogentsTracksLeavesThePatterns()
	{
		Song* song = Engine::getSong();
		ProjectJournal* journal = Engine::projectJournal();
		if (!song->countTracks(Track::Type::Pattern)) { actuate("add_track", {{"type", "pattern"}}); }
		const QJsonObject row = actuate("add_track", {{"type", "instrument"}, {"in", "patterns"}, {"name", "Steps"}});
		auto* steps = dynamic_cast<Track*>(aide::objectOf(row.value("id")));
		QVERIFY(steps);
		auto* first = dynamic_cast<MidiClip*>(steps->getClip(0));
		QVERIFY(first);
		first->addNote(Note(TimePos(48), TimePos(0), 60), false);

		const QJsonObject fill = actuate("add_track", {{"type", "pattern"}, {"name", "Fill"}});
		QVERIFY(fill.value("id").toInteger());
		const QJsonObject copy = actuate("clone_track", {{"id", fill.value("id")}});
		QVERIFY(copy.value("id").toInteger());
		QVERIFY(m_cogent->act("remove_track", {{"id", copy.value("id")}}).contains("result"));
		QVERIFY(rowsAreTheTracks());
		QVERIFY(patternsAreWhole());
		const auto tracks = song->tracks().size();
		const int patterns = Engine::patternStore()->numOfPatterns();

		// As Edit > Undo and Edit > Redo do.
		for (int times = 0; times < 4 && journal->canUndo(); ++times)
		{
			journal->undo();
			QVERIFY(patternsAreWhole());
			QVERIFY(rowsAreTheTracks());
		}
		while (journal->canRedo())
		{
			journal->redo();
			QVERIFY(patternsAreWhole());
			QVERIFY(rowsAreTheTracks());
		}
		// The tracks are as the cogent left them: adding and removing a track is not undone, as it is not
		// when the user does it. And the pattern has its step.
		QCOMPARE(song->tracks().size(), tracks);
		QCOMPARE(Engine::patternStore()->numOfPatterns(), patterns);
		QCOMPARE(dynamic_cast<Track*>(aide::objectOf(row.value("id"))), steps);
		QCOMPARE(steps->getClip(0), first);
		QCOMPARE(int(first->notes().size()), 1);
	}

	// LMMS takes no undo step of a whole song or of the whole pattern editor, and neither does the
	// cogent's surface now. Should one be taken, undoing it clears the tracks and makes them again, and
	// the window has to live through that: each pattern is a track that is there, and each row is a track's.
	void aWholeContainerIsPutBackUnderTheWindow()
	{
		ProjectJournal* journal = Engine::projectJournal();
		while (Engine::getSong()->countTracks(Track::Type::Pattern) < 2) { actuate("add_track", {{"type", "pattern"}}); }
		if (Engine::patternStore()->tracks().empty()) { actuate("add_track", {{"type", "instrument"}, {"in", "patterns"}}); }
		QVERIFY(rowsAreTheTracks());
		// A step in the second pattern, to see that the patterns come back with what they held.
		auto* second = dynamic_cast<MidiClip*>(Engine::patternStore()->tracks().front()->getClip(1));
		QVERIFY(second);
		second->addNote(Note(TimePos(48), TimePos(96), 60), false);
		const auto notes = second->notes().size();
		const auto same = [&] {
			auto* now = dynamic_cast<MidiClip*>(Engine::patternStore()->tracks().front()->getClip(1));
			return patternsAreWhole() && rowsAreTheTracks() && now && now->notes().size() == notes;
		};
		for (TrackContainer* container : {static_cast<TrackContainer*>(Engine::getSong()),
			static_cast<TrackContainer*>(Engine::patternStore())})
		{
			const auto inSong = Engine::getSong()->tracks().size();
			const auto inPatterns = Engine::patternStore()->tracks().size();
			const int patterns = Engine::patternStore()->numOfPatterns();
			container->addJournalCheckPoint();
			journal->undo();
			QVERIFY(same());
			journal->redo();
			QVERIFY(same());
			QCOMPARE(Engine::getSong()->tracks().size(), inSong);
			QCOMPARE(Engine::patternStore()->tracks().size(), inPatterns);
			QCOMPARE(Engine::patternStore()->numOfPatterns(), patterns);
		}
	}

	// The owner goes back to a version of the song in the Session window.
	void theOwnerGoesBackToAVersion()
	{
		QTemporaryDir folder;
		qputenv("LMMS_SESSION_DIR", folder.path().toUtf8());
		qputenv("LMMS_SESSION_PORT", "0");
		auto* session = getGUI()->findChild<AideSurface*>()->findChild<AideSession*>();
		QWidget* view = getGUI()->getAideSessionView();
		auto* tabs = view->findChild<QTabWidget*>("chats");
		auto* list = view->findChild<QListWidget*>("versions");
		auto* restore = view->findChild<QPushButton*>("restore");
		QVERIFY(!tabs->isTabVisible(2));
		Engine::getSong()->tempoModel().setValue(100);
		QString why;
		QVERIFY2(session->publish("Jam", &why), qPrintable(why));
		QVERIFY(tabs->isTabVisible(2));
		QCOMPARE(list->count(), 1);
		QVERIFY(!restore->isEnabled());
		Engine::getSong()->tempoModel().addJournalCheckPoint();
		Engine::getSong()->tempoModel().setValue(123);
		QTRY_COMPARE(list->count(), 2);
		QVERIFY2(list->item(0)->text().contains("tempo 100 → 123"), qPrintable(list->item(0)->text()));
		list->setCurrentRow(0);
		QVERIFY(!restore->isEnabled());
		list->setCurrentRow(1);
		QVERIFY(restore->isEnabled());
		restore->click();
		QCOMPARE(Engine::getSong()->getTempo(), 100);
		QCOMPARE(list->count(), 3);
		session->makePrivate();
		QVERIFY(!tabs->isTabVisible(2));
	}

	// In a session a change from someone else can load the whole song again while the user types. LMMS's own box
	// for a load takes the keyboard, and a key that presses its Cancel leaves a blank project in the song's place.
	void aLoadOfTheSessionsSongCannotBeCancelled()
	{
		QTemporaryDir folder;
		const QString path = folder.filePath("song.mmp");
		Song* song = Engine::getSong();
		for (int more = 0; more < 4; ++more) { Track::create(Track::Type::Instrument, song); }
		const auto tracks = song->tracks().size();
		QVERIFY(song->saveProjectFile(path));
		int boxes = 0;
		QTimer keys;
		connect(&keys, &QTimer::timeout, this, [&boxes] {
			for (QWidget* window : QApplication::topLevelWidgets())
			{
				auto* box = qobject_cast<QProgressDialog*>(window);
				if (!box || !box->isVisible() || boxes++ > 0) { continue; }
				// A space of what they are typing, where the keyboard then is.
				QWidget* at = box->focusWidget() ? box->focusWidget() : box->findChild<QPushButton*>();
				QTest::keyClick(at, Qt::Key_Space);
			}
		});
		keys.start(0);
		song->loadUnsavedProject(path, path);
		keys.stop();
		// The windows make their tracks when the event loop next runs.
		QCoreApplication::processEvents();
		QCOMPARE(song->tracks().size(), tracks);
		QCOMPARE(boxes, 0);
	}

	// Last, for nothing is left after it. The window takes the engine down with it while the event loop still
	// runs: what watches the song for the cogent is to be gone by then.
	void closingTheWindowLeavesNothingWatchingTheSong()
	{
		delete static_cast<QObject*>(getGUI()->mainWindow());
		QVERIFY(!Engine::getSong());
		QTest::qWait(1000);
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
