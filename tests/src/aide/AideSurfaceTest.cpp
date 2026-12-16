/*
 * AideSurfaceTest.cpp - what the AIDE surface tells a cogent of the user's actions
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

#include <QtTest>
#include <algorithm>
#include <cmath>
#include <functional>

#include "AideDescribe.h"
#include "AideSurface.h"
#include "AideTestCogent.h"
#include "AideWorkshop.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "NotePlayHandle.h"
#include "Piano.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "lmmsconfig.h"
#include "lmmsversion.h"

using namespace lmms;

// LMMS's engine and its AIDE surface, connected to a cogent that lives in
// this test (AideTestCogent.h). Everything is asked and seen as a cogent
// asks and sees it, over the SDK's real connection, so these tests are of
// what LMMS registers and how it answers. The protocol itself is the SDK's
// to test, and tests/aide/scripted-cogent.mjs runs a whole LMMS against the
// SDK's own peer.
class AideSurfaceTest : public QObject
{
	Q_OBJECT
private:
	AideTestCogent* m_cogent = nullptr;
	AideSurface* m_surface = nullptr;
	qsizetype m_told = 0;

	// The user's actions the cogent was told of since the last call, after the watcher's next looks.
	QJsonArray actions()
	{
		QTest::qWait(1200);
		const QJsonArray all = m_cogent->events("user_action");
		QJsonArray fresh;
		for (auto index = m_told; index < all.size(); ++index) { fresh.append(all.at(index)); }
		m_told = all.size();
		return fresh;
	}

	QJsonObject actuate(const QString& actuator, const QJsonObject& args)
	{
		const QJsonObject answer = m_cogent->act(actuator, args);
		if (!answer.contains("result")) { qWarning() << actuator << answer; }
		// An action's answer holds what the actuator said as `result`.
		return answer.value("result").toObject().value("result").toObject();
	}

	QJsonObject pulled(const QString& sensor, const QJsonObject& args = {})
	{
		const QJsonObject answer = m_cogent->pull(sensor, args);
		if (!answer.contains("result")) { qWarning() << sensor << args << answer; }
		// A pull's answer holds the reading as `value`.
		return answer.value("result").toObject().value("value").toObject();
	}

	// A track with a clip from the start of the song that holds these notes.
	QJsonObject trackWithNotes(const QString& name, const QJsonArray& notes)
	{
		const QJsonObject track = actuate("add_track", {{"type", "instrument"}, {"name", name}, {"instrument", "tripleoscillator"}});
		const QJsonObject clip = actuate("add_clip", {{"track", track.value("id")}, {"start", 0}});
		actuate("set_notes", {{"clip", clip.value("id")}, {"notes", notes}});
		return {{"track", track.value("id")}, {"clip", clip.value("id")}};
	}

	static QJsonObject named(const QJsonArray& tracks, const QString& name)
	{
		for (const QJsonValue track : tracks) { if (track.toObject().value("name") == name) { return track.toObject(); } }
		return {};
	}

private slots:
	void initTestCase()
	{
		// The plugins of this build, unless the caller names others.
		if (!qEnvironmentVariableIsSet("LMMS_PLUGIN_DIR")) { qputenv("LMMS_PLUGIN_DIR", AIDE_TEST_PLUGIN_DIR); }
		qputenv("AIDE_COWORLD", "cow_lmms");
		qputenv("AIDE_LEAGUE", "league_test");
		// Before the surface: where it connects is read when it is made.
		m_cogent = new AideTestCogent;
		// As main() does: a render plays notes.
		NotePlayHandleManager::init();
		Engine::init(true);
		Engine::projectJournal()->setJournalling(true);
		m_surface = new AideSurface(this);
		registerAideSensors(*m_surface);
		registerAideActuators(*m_surface);
		m_surface->start();
		QVERIFY(m_cogent->greeted());
		QVERIFY(m_cogent->subscribe("user_action").contains("result"));
		QVERIFY(m_cogent->subscribe("project").contains("result"));
	}

	void cleanupTestCase()
	{
		delete m_surface;
		delete m_cogent;
		Engine::destroy();
		NotePlayHandleManager::free();
	}

	void lmmsSaysWhatItIsAndWhatItHas()
	{
		QCOMPARE(m_cogent->path(), QString("/v2/workspaces/ws_test/aide/2/frontend"));
		QCOMPARE(m_cogent->firstFrame().value("auth").toObject().value("token").toString(), QString("test-credential"));
		const QJsonObject hello = m_cogent->hello();
		QCOMPARE(hello.value("app").toObject(), (QJsonObject{{"id", "lmms"}, {"name", "LMMS"}, {"version", LMMS_VERSION}, {"kind", "native"}}));
		QCOMPARE(hello.value("coworld").toObject(), (QJsonObject{{"id", "cow_lmms"}, {"league", "league_test"}}));
		QVERIFY(hello.value("guide").toString().contains("LMMS"));

		// Without LMMS's window there is no `view`.
		QCOMPARE(m_cogent->registered("sensors"), (QStringList{"project", "transport", "user_action", "levels", "library", "audio"}));
		const QJsonObject project = m_cogent->registration("sensors", "project");
		QCOMPARE(project.value("subscribe").toObject(), (QJsonObject{{"reports", "state"}, {"min_interval_ms", 250}}));
		QVERIFY(project.value("pull").toObject().value("args").toObject().value("properties").toObject().contains("bars"));
		// Every argument of a pull of the project may be left out.
		QVERIFY(!project.value("pull").toObject().value("args").toObject().contains("required"));
		QCOMPARE(m_cogent->registration("sensors", "user_action").value("subscribe").toObject().value("reports").toString(), QString("events"));
		QVERIFY(!m_cogent->registration("sensors", "transport").contains("pull"));
		QVERIFY(!m_cogent->registration("sensors", "audio").contains("subscribe"));
		QVERIFY(m_cogent->registration("sensors", "audio").contains("pull"));

		const QStringList actuators = m_cogent->registered("actuators");
		QCOMPARE(actuators.size(), 29);
		for (const char* each : {"set_control", "set_controls", "transport", "add_track", "set_notes", "add_effect", "undo", "open_project",
			"sweep_control", "play_notes"})
		{
			QVERIFY2(actuators.contains(each), each);
		}
		const QJsonObject args = m_cogent->registration("actuators", "add_track").value("args").toObject();
		QCOMPARE(args.value("type").toString(), QString("object"));
		QCOMPARE(args.value("required").toArray(), QJsonArray{"type"});
		QVERIFY(args.value("properties").toObject().value("type").toObject().value("enum").toArray().contains("instrument"));
		// Whether an argument may be left out is said by `required`, as JSON Schema says it.
		QVERIFY(!args.value("properties").toObject().value("name").toObject().contains("optional"));
	}

	void aKnobTheUserTurnsIsReportedWithItsOldValue()
	{
		const QJsonObject added = actuate("add_track", {{"type", "instrument"}, {"name", "Bass"}});
		auto* track = dynamic_cast<InstrumentTrack*>(aide::objectOf(added.value("id")));
		QVERIFY(track);
		// The cogent's own action is not told back to it.
		QCOMPARE(actions().size(), 0);

		// As a knob does: a checkpoint when the drag starts, then the value.
		track->volumeModel()->addJournalCheckPoint();
		track->volumeModel()->setValue(60);
		QJsonArray told = actions();
		QCOMPARE(told.size(), 1);
		QJsonObject action = told.at(0).toObject();
		QCOMPARE(action.value("change").toString(), QString("set"));
		QCOMPARE(action.value("before").toDouble(), 100.0);
		QCOMPARE(action.value("object").toObject().value("value").toDouble(), 60.0);
		QCOMPARE(action.value("object").toObject().value("id").toDouble(), double(track->volumeModel()->id()));
		QCOMPARE(action.value("object").toObject().value("of").toObject().value("name").toString(), QString("Bass"));

		// The drag goes on without another checkpoint: its later value is told too.
		track->volumeModel()->setValue(40);
		told = actions();
		QCOMPARE(told.size(), 1);
		QCOMPARE(told.at(0).toObject().value("before").toDouble(), 60.0);
		QCOMPARE(told.at(0).toObject().value("object").toObject().value("value").toDouble(), 40.0);

		// A knob that was touched and not moved is no action.
		track->panningModel()->addJournalCheckPoint();
		QCOMPARE(actions().size(), 0);
	}

	void whatTheCogentSetsIsNotReportedAsTheUsers()
	{
		const QJsonObject added = actuate("add_track", {{"type", "instrument"}});
		auto* track = dynamic_cast<InstrumentTrack*>(aide::objectOf(added.value("id")));
		QVERIFY(track);
		const QJsonObject set = actuate("set_control", {{"id", double(track->volumeModel()->id())}, {"value", 25}});
		QCOMPARE(set.value("value").toDouble(), 25.0);
		QCOMPARE(track->volumeModel()->value(), 25.0f);
		QCOMPARE(actions().size(), 0);
	}

	void aControlIsMovedForTheUserToHear()
	{
		const QJsonObject added = actuate("add_track", {{"type", "instrument"}, {"name", "Glide"}, {"instrument", "tripleoscillator"}});
		auto* track = dynamic_cast<InstrumentTrack*>(aide::objectOf(added.value("id")));
		QVERIFY(track);
		FloatModel* volume = track->volumeModel();
		const double id = double(volume->id());
		QCOMPARE(actions().size(), 0);

		// Down to 20 and back to 100, half a second each way.
		const QJsonObject moving = actuate("sweep_control", {{"id", id}, {"to", 20}, {"seconds", 0.5}, {"passes", 2}});
		QCOMPARE(moving.value("from").toDouble(), 100.0);
		QCOMPARE(moving.value("rests_at").toDouble(), 100.0);
		QCOMPARE(moving.value("moves_for_ms").toInt(), 1000);
		QCOMPARE(moving.value("control").toObject().value("of").toObject().value("name").toString(), QString("Glide"));
		QList<float> seen;
		QElapsedTimer clock;
		clock.start();
		while (clock.elapsed() < 1300)
		{
			QTest::qWait(15);
			if (seen.isEmpty() || seen.last() != volume->value()) { seen.append(volume->value()); }
		}
		// A glide and not a jump: many values on the way, down and then up, and at rest where it began.
		QVERIFY2(seen.size() > 8, qPrintable(QString::number(seen.size())));
		const auto lowest = std::min_element(seen.cbegin(), seen.cend());
		QVERIFY2(*lowest < 30, qPrintable(QString::number(*lowest)));
		QVERIFY(std::is_sorted(seen.cbegin(), lowest + 1, std::greater<float>()));
		QVERIFY(std::is_sorted(lowest, seen.cend()));
		QCOMPARE(volume->value(), 100.0f);
		// It is the cogent's doing, and none of it is told as the user's.
		QCOMPARE(actions().size(), 0);
		// One undo puts the control where it was before the motion, wherever the motion left it.
		actuate("sweep_control", {{"id", id}, {"to", 40}, {"seconds", 0.2}});
		QTRY_COMPARE_WITH_TIMEOUT(volume->value(), 40.0f, 2000);
		actuate("undo", {});
		QCOMPARE(volume->value(), 100.0f);

		// The user takes the knob while it moves: theirs is the last word.
		actuate("sweep_control", {{"id", id}, {"to", 0}, {"seconds", 5}});
		QTest::qWait(300);
		QVERIFY(volume->value() < 100.0f);
		volume->addJournalCheckPoint();
		volume->setValue(77);
		QTest::qWait(300);
		QCOMPARE(volume->value(), 77.0f);
		const QJsonArray told = actions();
		QVERIFY(!told.isEmpty());
		QCOMPARE(told.last().toObject().value("object").toObject().value("value").toDouble(), 77.0);

		// The user only presses the knob, and has not turned it yet: the motion ends there all the same.
		actuate("sweep_control", {{"id", id}, {"to", 0}, {"seconds", 5}});
		QTest::qWait(300);
		volume->addJournalCheckPoint();
		const float taken = volume->value();
		QVERIFY(taken < 77.0f);
		QTest::qWait(300);
		QCOMPARE(volume->value(), taken);
		volume->setValue(77);
		QTest::qWait(300);
		actions();

		// What the user does to another control while one moves is still told as theirs, to where they left it.
		FloatModel* panning = track->panningModel();
		actuate("sweep_control", {{"id", id}, {"to", 20}, {"seconds", 0.4}, {"passes", 2}});
		QTest::qWait(100);
		panning->addJournalCheckPoint();
		panning->setValue(30);
		QTest::qWait(200);
		panning->setValue(-40);
		QTRY_COMPARE_WITH_TIMEOUT(volume->value(), 77.0f, 3000);
		QTest::qWait(300);
		const QJsonArray others = actions();
		QVERIFY(!others.isEmpty());
		for (const QJsonValue each : others)
		{
			QCOMPARE(each.toObject().value("object").toObject().value("id").toDouble(), double(panning->id()));
		}
		QCOMPARE(others.last().toObject().value("object").toObject().value("value").toDouble(), -40.0);

		// A control is set on its own steps, as its knob sets it: a volume moves by tenths.
		actuate("set_control", {{"id", id}, {"value", 33.3333}});
		QCOMPARE(volume->value(), 33.3f);
		actuate("sweep_control", {{"id", id}, {"to", 77.0421}, {"seconds", 0.2}});
		QTRY_COMPARE_WITH_TIMEOUT(volume->value(), 77.0f, 2000);

		// A knob with a logarithmic scale is moved along its travel: evenly for the hand, and so slowly through
		// the low values and fast through the high ones. It ends on the value asked for.
		FloatModel* cutoff = nullptr;
		for (auto* model : track->findChildren<FloatModel*>())
		{
			if (model->displayName().endsWith("Cutoff frequency", Qt::CaseInsensitive)) { cutoff = model; }
		}
		QVERIFY(cutoff);
		cutoff->setScaleLogarithmic(true);
		const float low = cutoff->minValue() + 100, high = cutoff->maxValue() - 100;
		// Halfway through its time the knob is at most halfway along its travel, which is under a quarter of the
		// way between the two values: a knob moved evenly along its value would be near halfway between them by
		// then. The clock here starts before the motion's own, so a look is never later in the motion than this
		// clock says. A machine too busy to look in those moments has seen nothing, and the motion is made again.
		bool looked = false;
		for (int attempt = 0; attempt < 5 && !looked; ++attempt)
		{
			QElapsedTimer travel;
			travel.start();
			QVERIFY(m_cogent->act("sweep_control", {{"id", double(cutoff->id())}, {"from", low}, {"to", high}, {"seconds", 0.6}}).contains("result"));
			QList<float> rising;
			while (travel.elapsed() < 900)
			{
				QTest::qWait(15);
				const float value = cutoff->value();
				const qint64 at = travel.elapsed();
				if (at >= 250 && at <= 300)
				{
					looked = true;
					QVERIFY2(value < low + (high - low) * 0.28f, qPrintable(QString("%1 at %2 ms").arg(value).arg(at)));
				}
				if (rising.isEmpty() || rising.last() != value) { rising.append(value); }
			}
			QVERIFY(std::is_sorted(rising.cbegin(), rising.cend()));
			QTRY_COMPARE_WITH_TIMEOUT(cutoff->value(), aide::onGrid(cutoff, high), 3000);
			if (looked) { QVERIFY2(rising.size() > 5, qPrintable(QString::number(rising.size()))); }
		}
		QVERIFY(looked);

		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("sweep_control", {{"id", id}, {"to", 500}, {"seconds", 1}})), QString("invalid"));
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("sweep_control", {{"id", id}, {"to", 50}, {"seconds", 600}})), QString("invalid"));
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("sweep_control", {{"id", id}, {"seconds", 1}})), QString("invalid"));
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("sweep_control", {{"id", double(track->findChild<BoolModel*>()->id())}, {"to", 1}, {"seconds", 1}})), QString("invalid"));
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("sweep_control", {{"id", 1}, {"to", 1}, {"seconds", 1}})), QString("invalid"));
		QCOMPARE(volume->value(), 77.0f);
		actions();
	}

	void notesAreHeldForTheUserToHear()
	{
		const QJsonObject added = actuate("add_track", {{"type", "instrument"}, {"name", "Chord"}, {"instrument", "tripleoscillator"}});
		auto* track = dynamic_cast<InstrumentTrack*>(aide::objectOf(added.value("id")));
		QVERIFY(track);
		const QJsonObject held = actuate("play_notes", {{"track", added.value("id")}, {"keys", QJsonArray{60, 64, 67}}, {"seconds", 0.3}});
		QCOMPARE(held.value("keys").toArray().size(), 3);
		QCOMPARE(held.value("velocity").toInt(), 100);
		for (int key : {60, 64, 67}) { QVERIFY(track->pianoModel()->isKeyPressed(key)); }
		QVERIFY(!track->pianoModel()->isKeyPressed(62));
		QTRY_VERIFY_WITH_TIMEOUT(!track->pianoModel()->isKeyPressed(60) && !track->pianoModel()->isKeyPressed(67), 2000);
		// Nothing is written into the project, and nothing is told as the user's.
		QCOMPARE(track->numOfClips(), 0);
		QCOMPARE(actions().size(), 0);

		// A key pressed again while it is held is held for as long as the newest press says.
		actuate("play_notes", {{"track", added.value("id")}, {"keys", QJsonArray{60}}, {"seconds", 0.3}});
		QTest::qWait(150);
		actuate("play_notes", {{"track", added.value("id")}, {"keys", QJsonArray{60}}, {"seconds", 0.8}});
		QTest::qWait(400);
		QVERIFY(track->pianoModel()->isKeyPressed(60));
		QTRY_VERIFY_WITH_TIMEOUT(!track->pianoModel()->isKeyPressed(60), 2000);

		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("play_notes", {{"track", added.value("id")}, {"keys", QJsonArray{200}}})), QString("invalid"));
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("play_notes", {{"track", added.value("id")}, {"keys", QJsonArray{}}})), QString("invalid"));
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("play_notes", {{"track", 1}, {"keys", QJsonArray{60}}})), QString("invalid"));
	}

	void notesTheUserWritesAreReportedWithTheClip()
	{
		const QJsonObject added = actuate("add_track", {{"type", "instrument"}, {"name", "Keys"}});
		const QJsonObject clip = actuate("add_clip", {{"track", added.value("id")}, {"start", 0}});
		auto* midi = dynamic_cast<MidiClip*>(aide::objectOf(clip.value("id")));
		QVERIFY(midi);
		QCOMPARE(actions().size(), 0);

		// As the piano roll does.
		midi->addJournalCheckPoint();
		midi->addNote(Note(TimePos(48), TimePos(96), 64), false);
		const QJsonArray told = actions();
		QCOMPARE(told.size(), 1);
		const QJsonObject object = told.at(0).toObject().value("object").toObject();
		QCOMPARE(told.at(0).toObject().value("change").toString(), QString("edited"));
		QCOMPARE(object.value("track").toObject().value("name").toString(), QString("Keys"));
		QCOMPARE(object.value("notes").toArray().size(), 1);
		QCOMPARE(object.value("notes").toArray().at(0).toObject().value("key").toInt(), 64);
		QCOMPARE(object.value("notes").toArray().at(0).toObject().value("pos").toInt(), 96);

		// As a drag of the clip does: one checkpoint when it starts, and the clip goes on moving.
		midi->movePosition(TimePos(192));
		QJsonArray moved = actions();
		QCOMPARE(moved.size(), 1);
		QCOMPARE(moved.at(0).toObject().value("change").toString(), QString("edited"));
		QCOMPARE(moved.at(0).toObject().value("object").toObject().value("start").toInt(), 192);
		midi->movePosition(TimePos(384));
		// Told while the user may still be at it, not a second later.
		QVERIFY(QTest::qWaitFor([&] { return m_cogent->events("user_action").size() > m_told; }, 700));
		QCOMPARE(actions().size(), 1);

		// What the cogent does to the clip the user has just moved is not the user's.
		actuate("set_notes", {{"clip", clip.value("id")}, {"notes", QJsonArray{QJsonObject{{"pos", 0}, {"len", 48}, {"key", 60}}}}});
		QCOMPARE(actions().size(), 0);
	}

	void theProjectIsPushedAsAnOutlineAndPulledForTheRest()
	{
		const auto pushes = m_cogent->senses("project").size();
		QVERIFY(pushes > 0);
		// A note in each of bars 1, 2 and 3.
		const QJsonObject made = trackWithNotes("Lead", {QJsonObject{{"pos", 0}, {"len", 48}, {"key", 60}},
			QJsonObject{{"pos", 192}, {"len", 48}, {"key", 62}}, QJsonObject{{"pos", 384}, {"len", 48}, {"key", 64}}});

		// What the cogent changed is pushed to it, as what anybody changes is.
		QVERIFY(QTest::qWaitFor([&] {
			return named(m_cogent->newest("project").value("tracks").toArray(), "Lead").value("clip_count").toInt() == 1;
		}, 3000));
		const QJsonObject outline = m_cogent->newest("project");
		QCOMPARE(outline, aide::describeProject(AideDetail::Outline));
		QCOMPARE(outline.value("detail").toString(), QString("outline"));
		const QJsonObject outlined = named(outline.value("tracks").toArray(), "Lead");
		QCOMPARE(outlined.value("id"), made.value("track"));
		QVERIFY(!outlined.contains("controls"));
		QVERIFY(!outlined.contains("clips"));
		QVERIFY(!outline.value("mixer").toArray().at(0).toObject().contains("effects"));
		// Each push counts on from the last, and a project that rests is not pushed again.
		const QList<QJsonObject> pushed = m_cogent->senses("project");
		for (qsizetype index = 0; index < pushed.size(); ++index) { QCOMPARE(pushed.at(index).value("seq").toInt(), int(index) + 1); }
		QTest::qWait(700);
		QCOMPARE(m_cogent->senses("project").size(), pushed.size());

		// Without arguments: everything.
		const QJsonObject everything = pulled("project");
		QCOMPARE(everything.value("detail").toString(), QString("everything"));
		const QJsonObject whole = named(everything.value("tracks").toArray(), "Lead");
		QVERIFY(whole.value("controls").toArray().size() > 0);
		QCOMPARE(whole.value("clips").toArray().at(0).toObject().value("notes").toArray().size(), 3);
		QCOMPARE(everything.value("tracks").toArray().size(), outline.value("tracks").toArray().size());

		// One track, one clip, one mixer channel.
		const QJsonObject track = pulled("project", {{"track", made.value("track")}});
		QCOMPARE(track.value("name").toString(), QString("Lead"));
		QCOMPARE(track.value("in").toString(), QString("song"));
		QCOMPARE(track.value("clips").toArray().at(0).toObject().value("notes").toArray().size(), 3);
		const QJsonObject clip = pulled("project", {{"clip", made.value("clip")}});
		QCOMPARE(clip.value("track").toObject().value("name").toString(), QString("Lead"));
		QCOMPARE(clip.value("notes").toArray().size(), 3);
		const QJsonObject master = pulled("project", {{"mixer_channel", 0}});
		QVERIFY(master.value("master").toBool());
		QVERIFY(master.contains("effects"));

		// Some bars: what lies in them, placed as in the whole clip.
		const QJsonObject second = pulled("project", {{"clip", made.value("clip")}, {"bars", QJsonArray{2, 2}}});
		QCOMPARE(second.value("notes").toArray().size(), 1);
		QCOMPARE(second.value("notes").toArray().at(0).toObject().value("pos").toInt(), 192);
		QCOMPARE(second.value("note_count").toInt(), 3);
		QCOMPARE(second.value("range").toObject().value("start").toInt(), 192);
		QCOMPARE(second.value("range").toObject().value("end").toInt(), 384);
		const QJsonObject later = pulled("project", {{"track", made.value("track")}, {"bars", QJsonArray{5, 8}}});
		QCOMPARE(later.value("clips").toArray().size(), 0);
		QCOMPARE(later.value("clip_count").toInt(), 1);

		// A level of detail.
		const QJsonObject counted = pulled("project", {{"track", made.value("track")}, {"detail", "no_notes"}});
		QVERIFY(!counted.value("clips").toArray().at(0).toObject().contains("notes"));
		QCOMPARE(counted.value("clips").toArray().at(0).toObject().value("note_count").toInt(), 3);
		QVERIFY(counted.contains("controls"));
		// The instrument's own knobs are among the track's controls, and can be set by their id.
		qint64 waveShape = 0;
		for (const QJsonValue each : counted.value("controls").toArray())
		{
			if (each.toObject().value("name") == "Instrument > Osc 1 wave shape") { waveShape = static_cast<qint64>(each.toObject().value("id").toDouble()); }
		}
		QVERIFY2(waveShape != 0, "The TripleOscillator's Osc 1 wave shape is not among the track's controls.");
		QCOMPARE(actuate("set_control", {{"id", waveShape}, {"value", 2}}).value("value").toInt(), 2);
		QVERIFY(!pulled("project", {{"track", made.value("track")}, {"detail", "no_controls"}}).contains("controls"));
	}

	void theTransportAndTheLibraryAreSubscribedTo()
	{
		QVERIFY(m_cogent->subscribe("transport").contains("result"));
		QVERIFY(QTest::qWaitFor([&] { return !m_cogent->senses("transport").isEmpty(); }, 3000));
		QCOMPARE(m_cogent->newest("transport").value("playing").toBool(true), false);
		// Wherever the cogent leaves the position, the newest push says so.
		actuate("transport", {{"action", "stop"}, {"position", 96}});
		QVERIFY(QTest::qWaitFor([&] { return m_cogent->newest("transport") == aide::describeTransport(); }, 3000));
		QVERIFY(m_cogent->unsubscribe("transport").contains("result"));

		QVERIFY(m_cogent->subscribe("library").contains("result"));
		QVERIFY(QTest::qWaitFor([&] { return !m_cogent->senses("library").isEmpty(); }, 3000));
		QCOMPARE(m_cogent->newest("library"), aide::describeLibrary());
		QVERIFY(m_cogent->unsubscribe("library").contains("result"));
	}

	void whatCannotBeDoneOrReadSaysWhy()
	{
		const auto refused = [this](const QString& sensor, const QJsonValue& args, const QString& kind, const QString& why) {
			const QJsonObject answer = m_cogent->request("pull", {{"sensor", sensor}, {"args", args}});
			const bool so = AideTestCogent::kindOf(answer) == kind && AideTestCogent::whyOf(answer).contains(why);
			if (!so) { qWarning() << sensor << args << answer; }
			return so;
		};
		QVERIFY(refused("spectrum", QJsonObject(), "not_found", "spectrum"));
		// Subscribed to, not pulled.
		QVERIFY(refused("user_action", QJsonObject(), "not_found", "user_action"));
		QVERIFY(refused("transport", QJsonObject(), "not_found", "transport"));
		QVERIFY(refused("project", QJsonObject{{"track", 987654321}}, "invalid", "id of a track"));
		QVERIFY(refused("project", QJsonObject{{"track", 1}, {"clip", 2}}, "invalid", "Name one of"));
		QVERIFY(refused("project", QJsonObject{{"bars", QJsonArray{0, 2}}}, "invalid", "counted from 1"));
		QVERIFY(refused("project", QJsonObject{{"detail", "all"}}, "invalid", "`detail` is one of"));
		QVERIFY(refused("project", QJsonObject{{"tracks", 1}}, "invalid", "not `tracks`"));
		QVERIFY(refused("project", 3, "invalid", "`args` is an object"));
		QVERIFY(refused("audio", QJsonObject{{"mixer_channel", 99}}, "invalid", "index of a mixer channel"));
		// Pulled, not subscribed to.
		QCOMPARE(AideTestCogent::kindOf(m_cogent->subscribe("audio")), QString("not_found"));

		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("make_coffee", {})), QString("not_found"));
		// LMMS answered `configure_sensor` once. A cogent subscribes and unsubscribes instead.
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("configure_sensor", {{"sensor", "levels"}, {"enabled", false}})), QString("not_found"));
		const QJsonObject unknown = m_cogent->act("set_control", {{"id", 987654321}, {"value", 1}});
		QCOMPARE(AideTestCogent::kindOf(unknown), QString("invalid"));
		QVERIFY(!AideTestCogent::whyOf(unknown).isEmpty());
		QCOMPARE(AideTestCogent::kindOf(m_cogent->request("act", {{"actuator", "add_track"}, {"args", 3}})), QString("invalid"));
	}

	void someBarsOfAMixerChannelAreHeard()
	{
		// Notes in bar 1 and none after, on a mixer channel of its own.
		const QJsonObject made = trackWithNotes("Heard", {QJsonObject{{"pos", 0}, {"len", 96}, {"key", 57}},
			QJsonObject{{"pos", 96}, {"len", 96}, {"key", 64}}});
		const int channel = actuate("add_mixer_channel", {{"name", "Heard"}}).value("index").toInt();
		QVERIFY(channel > 0);
		auto* track = dynamic_cast<InstrumentTrack*>(aide::objectOf(made.value("track")));
		QVERIFY(track);
		// As the mixer's window does when it has a new channel: without a window, nothing else does.
		track->mixerChannelModel()->setRange(0, Engine::mixer()->numChannels() - 1);
		track->mixerChannelModel()->setValue(channel);
		Song* song = Engine::getSong();
		song->setPlayPos(96, Song::PlayMode::Song);
		// Setting the channel here, in the user's place, is told as the user's: after that, nothing is.
		actions();

		const QJsonObject heard = pulled("audio", {{"mixer_channel", channel}, {"bars", QJsonArray{1, 1}}});
#ifdef LMMS_HAVE_OGGVORBIS
		const QString format = "ogg", magic = "OggS";
#else
		const QString format = "wav", magic = "RIFF";
#endif
		QCOMPARE(heard.value("format").toString(), format);
		QCOMPARE(heard.value("mime").toString(), "audio/" + format);
		QCOMPARE(heard.value("name").toString(), QString("Heard"));
		QCOMPARE(heard.value("silent").toBool(), false);
		QVERIFY(heard.value("peak").toObject().value("left").toDouble() > 0.01);
		QVERIFY(heard.value("rms").toObject().value("left").toDouble() > 0.001);
		// A 4/4 bar at the new project's 140 beats a minute.
		const double bar = 4 * 60.0 / song->getTempo();
		QVERIFY2(std::abs(heard.value("seconds").toDouble() - bar) < 0.1, qPrintable(heard.value("seconds").toVariant().toString()));
		const QByteArray audio = QByteArray::fromBase64(heard.value("base64").toString().toLatin1());
		QCOMPARE(static_cast<int>(audio.size()), heard.value("bytes").toInt());
		QVERIFY(audio.startsWith(magic.toLatin1()));
		QVERIFY(audio.size() > 2000 && audio.size() < 700000);

		// The master carries it too; an empty bar and a channel nothing plays into are silent.
		QCOMPARE(pulled("audio", {{"bars", QJsonArray{1, 1}}}).value("silent").toBool(), false);
		QCOMPARE(pulled("audio", {{"mixer_channel", channel}, {"bars", QJsonArray{4, 4}}}).value("silent").toBool(), true);
		const int unused = actuate("add_mixer_channel", {{"name", "Unused"}}).value("index").toInt();
		QCOMPARE(pulled("audio", {{"mixer_channel", unused}, {"bars", QJsonArray{1, 1}}}).value("silent").toBool(), true);
		const QJsonObject wave = pulled("audio", {{"mixer_channel", channel}, {"bars", QJsonArray{1, 1}}, {"format", "wav"}});
		QVERIFY(QByteArray::fromBase64(wave.value("base64").toString().toLatin1()).startsWith("RIFF"));

		// The render leaves LMMS as it was, and is nobody's action.
		QCOMPARE(song->isPlaying(), false);
		QCOMPARE(song->isExporting(), false);
		QCOMPARE(song->getPlayPos(Song::PlayMode::Song).getTicks(), 96);
		QCOMPARE(actions().size(), 0);

		// Too much to return is refused, not cut short, and so is a render over what the user hears.
		QJsonObject answer = m_cogent->pull("audio", {{"bars", QJsonArray{1, 60}}});
		QCOMPARE(AideTestCogent::kindOf(answer), QString("invalid"));
		QVERIFY(AideTestCogent::whyOf(answer).contains("Ask for fewer bars"));
		song->playSong();
		answer = m_cogent->pull("audio", {{"bars", QJsonArray{1, 1}}});
		QCOMPARE(AideTestCogent::kindOf(answer), QString("busy"));
		QVERIFY(AideTestCogent::whyOf(answer).contains("LMMS is playing"));
		song->stop();
	}

	void nothingIsChangedWhileAReadingIsMade()
	{
		const int tracks = Engine::getSong()->tracks().size();
		// One after the other, without waiting: the render is under way when the next two arrive.
		const QString render = m_cogent->post("pull", {{"sensor", "audio"}, {"args", QJsonObject{{"bars", QJsonArray{1, 2}}}}});
		const QString change = m_cogent->post("act", {{"actuator", "add_track"}, {"args", QJsonObject{{"type", "instrument"}}}});
		const QString another = m_cogent->post("pull", {{"sensor", "audio"}, {"args", QJsonObject{{"bars", QJsonArray{1, 1}}}}});

		const QJsonObject refused = m_cogent->answer(change);
		QCOMPARE(AideTestCogent::kindOf(refused), QString("busy"));
		QVERIFY(AideTestCogent::whyOf(refused).contains("making a reading"));
		// Worth sending again, and when.
		QCOMPARE(refused.value("error").toObject().value("data").toObject().value("retry_after_ms").toInt(), 1000);
		const QJsonObject second = m_cogent->answer(another);
		QCOMPARE(AideTestCogent::kindOf(second), QString("busy"));
		QVERIFY(AideTestCogent::whyOf(second).contains("rendering already"));
		QVERIFY(m_cogent->answer(render).value("result").toObject().value("value").toObject().contains("base64"));
		QVERIFY(!m_surface->reading());
		QCOMPARE(int(Engine::getSong()->tracks().size()), tracks);
		// Sent again, it is done.
		QVERIFY(m_cogent->act("add_track", {{"type", "instrument"}}).contains("result"));
	}

	void theChatIsTheSdks()
	{
		softmax::aide::AideChat* chat = m_surface->aide()->chat();
		QVERIFY(m_surface->aide()->connection().ready);
		QCOMPARE(chat->thread(), QString("thread_test"));
		m_cogent->say("Which track?", true);
		QVERIFY(QTest::qWaitFor([&] { return chat->messages().size() == 1; }, 3000));
		QVERIFY(chat->messages().last().asks);
		chat->send("The bass.");
		QVERIFY(QTest::qWaitFor([&] { return chat->messages().size() == 2 && chat->pending().isEmpty(); }, 3000));
		QCOMPARE(chat->messages().last().role, QString("user"));
		QCOMPARE(m_cogent->messages().last().toObject().value("text").toString(), QString("The bass."));
	}

	// Last: it loads other projects over the one the tests above built.
	void aRestartBringsTheProjectBack()
	{
		QTemporaryDir folder;
		QVERIFY(folder.isValid());
		Song* song = Engine::getSong();
		const auto bytes = [](const QString& path) {
			QFile file(path);
			return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
		};

		// A project on disk that the user has changed since: it comes back changed, under its name, and unsaved.
		const QString mine = folder.filePath("mine.mmp");
		song->tempoModel().setValue(97);
		QVERIFY(song->guiSaveProjectAs(mine));
		QVERIFY(!song->isModified());
		const QByteArray saved = bytes(mine);
		song->tempoModel().setValue(123);
		song->setModified();
		QString note = aideSaveForRestart(folder.path());
		QVERIFY(!note.isEmpty());
		song->createNewProject();
		QVERIFY(aideResumeAfterRestart(note));
		QCOMPARE(song->getTempo(), 123);
		QCOMPARE(song->projectFileName(), mine);
		QVERIFY(song->isModified());
		QCOMPARE(bytes(mine), saved);
		// What the restart left for it is gone, and is not one of the user's recent projects.
		QCOMPARE(QDir(folder.path()).entryList(QDir::Files), QStringList{"mine.mmp"});
		QVERIFY(!ConfigManager::inst()->recentlyOpenedProjects().contains(folder.filePath("restart.mmp")));

		// A project that is on disk as it is comes back from there, with nothing to save.
		QVERIFY(song->guiSaveProjectAs(mine));
		note = aideSaveForRestart(folder.path());
		QVERIFY(QFileInfo::exists(folder.filePath("restart.json")));
		QVERIFY(!QFileInfo::exists(folder.filePath("restart.mmp")));
		song->createNewProject();
		QVERIFY(aideResumeAfterRestart(note));
		QCOMPARE(song->getTempo(), 123);
		QCOMPARE(song->projectFileName(), mine);
		QVERIFY(!song->isModified());

		// A project that was never saved comes back with no name.
		song->createNewProject();
		song->tempoModel().setValue(88);
		note = aideSaveForRestart(folder.path());
		song->createNewProject();
		QVERIFY(aideResumeAfterRestart(note));
		QCOMPARE(song->getTempo(), 88);
		QVERIFY(song->projectFileName().isEmpty());
		QVERIFY(song->isModified());

		// A copy of LMMS that was not restarted has no note.
		QVERIFY(!aideResumeAfterRestart({}));
		QVERIFY(!aideResumeAfterRestart(folder.filePath("restart.json")));
	}
};

QTEST_GUILESS_MAIN(AideSurfaceTest)
#include "AideSurfaceTest.moc"
