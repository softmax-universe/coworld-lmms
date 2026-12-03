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

#include "AideDescribe.h"
#include "AideSurface.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "ProjectJournal.h"
#include "Song.h"

using namespace lmms;

// The surface is never connected here: these tests are of what it gathers
// from LMMS, not of the relay. tests/aide/scripted-cogent.mjs is the test
// of a running LMMS against a relay.
class AideSurfaceTest : public QObject
{
	Q_OBJECT
private:
	AideSurface* m_surface = nullptr;

	// The user's actions gathered since the last call, after the watcher's next look.
	QJsonArray actions()
	{
		const auto before = m_surface->pendingEvents("user_action").size();
		QTest::qWait(1200);
		QJsonArray fresh;
		const QJsonArray all = m_surface->pendingEvents("user_action");
		for (auto index = before; index < all.size(); ++index) { fresh.append(all.at(index)); }
		return fresh;
	}

	QJsonObject actuate(const QString& actuator, const QJsonObject& args)
	{
		const QJsonObject answer = m_surface->act({{"kind", "actuate"}, {"actuator", actuator}, {"args", args}});
		if (!answer.value("ok").toBool()) { qWarning() << actuator << answer; }
		return answer.value("result").toObject();
	}

private slots:
	void initTestCase()
	{
		Engine::init(true);
		Engine::projectJournal()->setJournalling(true);
		m_surface = new AideSurface(this);
		registerAideSensors(*m_surface);
		registerAideActuators(*m_surface);
	}

	void cleanupTestCase()
	{
		delete m_surface;
		Engine::destroy();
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
	}

	void theProjectSaysLessWhenTheRelayHasNoRoom()
	{
		const QJsonObject everything = m_surface->readSensor("project", 0).toObject();
		const QJsonObject outline = m_surface->readSensor("project", 3).toObject();
		QVERIFY(!everything.contains("omitted"));
		QVERIFY(everything.value("tracks").toArray().at(0).toObject().contains("controls"));
		QCOMPARE(outline.value("omitted").toArray().size(), 3);
		QVERIFY(!outline.value("tracks").toArray().at(0).toObject().contains("controls"));
		QCOMPARE(outline.value("tracks").toArray().size(), everything.value("tracks").toArray().size());
	}
};

QTEST_GUILESS_MAIN(AideSurfaceTest)
#include "AideSurfaceTest.moc"
