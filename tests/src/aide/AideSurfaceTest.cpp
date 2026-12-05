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

#include <QSignalSpy>
#include <QtTest>
#include <cmath>

#include "AideDescribe.h"
#include "AideSurface.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "NotePlayHandle.h"
#include "ProjectJournal.h"
#include "Song.h"
#include "lmmsconfig.h"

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

	// What a `surface.pull` of this sensor is answered with, when the answer comes.
	QJsonObject pull(const QString& sensor, const QJsonObject& args = {})
	{
		QJsonObject answer;
		const QString rejected = m_surface->pull({{"sensor", sensor}, {"args", args}},
			[&answer](const QJsonObject& reading) { answer = reading; });
		if (!rejected.isEmpty()) { return {{"rejected", rejected}}; }
		if (!QTest::qWaitFor([&answer] { return !answer.isEmpty(); }, 30000)) { return {{"rejected", "No answer."}}; }
		return answer;
	}

	QJsonObject pulled(const QString& sensor, const QJsonObject& args = {})
	{
		const QJsonObject answer = pull(sensor, args);
		if (!answer.value("ok").toBool()) { qWarning() << sensor << args << answer; }
		return answer.value("value").toObject();
	}

	// A track with a clip from the start of the song that holds these notes.
	QJsonObject trackWithNotes(const QString& name, const QJsonArray& notes)
	{
		const QJsonObject track = actuate("add_track", {{"type", "instrument"}, {"name", name}, {"instrument", "tripleoscillator"}});
		const QJsonObject clip = actuate("add_clip", {{"track", track.value("id")}, {"start", 0}});
		actuate("set_notes", {{"clip", clip.value("id")}, {"notes", notes}});
		return {{"track", track.value("id")}, {"clip", clip.value("id")}};
	}

private slots:
	void initTestCase()
	{
		// The plugins of this build, unless the caller names others.
		if (!qEnvironmentVariableIsSet("LMMS_PLUGIN_DIR")) { qputenv("LMMS_PLUGIN_DIR", AIDE_TEST_PLUGIN_DIR); }
		// As main() does: a render plays notes.
		NotePlayHandleManager::init();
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
		NotePlayHandleManager::free();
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

	void theChatIsReadBackFromItsStart()
	{
		QSignalSpy cleared(m_surface, &AideSurface::chatCleared);
		QSignalSpy told(m_surface, &AideSurface::chatMessage);
		const auto record = [](int sequence, const QString& role, const QString& text, const QString& kind = "message") {
			return QJsonObject{{"sequence", sequence}, {"kind", kind},
				{"message", QJsonObject{{"role", role}, {"content", text}}}};
		};
		// As the harness answers `chat.history`: the newest page first, each page oldest first, with the
		// cursor of the page before it.
		QCOMPARE(m_surface->takeHistory({{"items", QJsonArray{record(4, "user", "four"), record(5, "assistant", "five")}},
			{"next_cursor", "4"}}), QString("4"));
		// Nothing is shown until the chat is whole.
		QCOMPARE(cleared.size(), 0);
		QCOMPARE(told.size(), 0);
		QCOMPARE(m_surface->takeHistory({{"items", QJsonArray{record(1, "user", "one"), record(2, "assistant", "two"),
			record(3, "assistant", "carry on", "continuation")}}, {"next_cursor", QJsonValue()}}), QString());
		QCOMPARE(cleared.size(), 1);
		QStringList shown;
		for (const auto& each : told) { shown.append(each.at(0).toString() + " " + each.at(2).toString()); }
		// The oldest at the top, and not the harness's own word to the agent.
		QCOMPARE(shown, (QStringList{"user one", "assistant two", "user four", "assistant five"}));

		// A chat read again starts over: nothing of the last reading is shown twice.
		told.clear();
		QCOMPARE(m_surface->takeHistory({{"items", QJsonArray{record(6, "user", "six")}}, {"next_cursor", QJsonValue()}}), QString());
		QCOMPARE(told.size(), 1);
		QCOMPARE(cleared.size(), 2);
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

		// As a drag of the clip does: one checkpoint when it starts, and the clip goes on moving.
		midi->movePosition(TimePos(192));
		QJsonArray moved = actions();
		QCOMPARE(moved.size(), 1);
		QCOMPARE(moved.at(0).toObject().value("change").toString(), QString("edited"));
		QCOMPARE(moved.at(0).toObject().value("object").toObject().value("start").toInt(), 192);
		midi->movePosition(TimePos(384));
		// Told while the user may still be at it, not a second later.
		const auto before = m_surface->pendingEvents("user_action").size();
		QVERIFY(QTest::qWaitFor([&] { return m_surface->pendingEvents("user_action").size() > before; }, 700));
		QCOMPARE(actions().size(), 0);

		// What the cogent does to the clip the user has just moved is not the user's.
		actuate("set_notes", {{"clip", clip.value("id")}, {"notes", QJsonArray{QJsonObject{{"pos", 0}, {"len", 48}, {"key", 60}}}}});
		QCOMPARE(actions().size(), 0);
	}

	void theProjectIsPushedAsAnOutlineAndPulledForTheRest()
	{
		// A note in each of bars 1, 2 and 3.
		const QJsonObject made = trackWithNotes("Lead", {QJsonObject{{"pos", 0}, {"len", 48}, {"key", 60}},
			QJsonObject{{"pos", 192}, {"len", 48}, {"key", 62}}, QJsonObject{{"pos", 384}, {"len", 48}, {"key", 64}}});
		const auto named = [](const QJsonArray& tracks, const QString& name) {
			for (const QJsonValue track : tracks) { if (track.toObject().value("name") == name) { return track.toObject(); } }
			return QJsonObject();
		};

		const QJsonObject outline = m_surface->readSensor("project").toObject();
		QCOMPARE(outline.value("detail").toString(), QString("outline"));
		const QJsonObject outlined = named(outline.value("tracks").toArray(), "Lead");
		QCOMPARE(outlined.value("id"), made.value("track"));
		QCOMPARE(outlined.value("clip_count").toInt(), 1);
		QVERIFY(!outlined.contains("controls"));
		QVERIFY(!outlined.contains("clips"));
		QVERIFY(!outline.value("mixer").toArray().at(0).toObject().contains("effects"));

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
		QVERIFY(!pulled("project", {{"track", made.value("track")}, {"detail", "no_controls"}}).contains("controls"));

		// A sensor without arguments is pulled for what it pushes.
		QCOMPARE(pulled("transport").value("playing").toBool(), false);
	}

	void aPullThatCannotBeAnsweredSaysWhy()
	{
		const auto error = [this](const QString& sensor, const QJsonObject& args) {
			const QJsonObject answer = pull(sensor, args);
			return answer.value("ok").toBool(true) ? QString() : answer.value("error").toString();
		};
		QVERIFY(error("spectrum", {}).contains("no sensor named spectrum"));
		QVERIFY(error("user_action", {}).contains("nothing to pull"));
		QVERIFY(error("project", {{"track", 987654321}}).contains("id of a track"));
		QVERIFY(error("project", {{"track", 1}, {"clip", 2}}).contains("Name one of"));
		QVERIFY(error("project", {{"bars", QJsonArray{0, 2}}}).contains("counted from 1"));
		QVERIFY(error("project", {{"detail", "all"}}).contains("`detail` is one of"));
		QVERIFY(error("project", {{"tracks", 1}}).contains("not `tracks`"));
		QVERIFY(error("audio", {{"mixer_channel", 99}}).contains("index of a mixer channel"));
		// Not a pull at all: refused, and answered nothing.
		bool answered = false;
		QVERIFY(!m_surface->pull({{"args", QJsonObject()}}, [&answered](const QJsonObject&) { answered = true; }).isEmpty());
		QVERIFY(!m_surface->pull({{"sensor", "project"}, {"args", 3}}, [&answered](const QJsonObject&) { answered = true; }).isEmpty());
		QVERIFY(!answered);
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
		const auto told = m_surface->pendingEvents("user_action").size();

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
		QTest::qWait(1200);
		QCOMPARE(m_surface->pendingEvents("user_action").size(), told);

		// Too much to return is refused, not cut short, and so is a render over what the user hears.
		QVERIFY(pull("audio", {{"bars", QJsonArray{1, 60}}}).value("error").toString().contains("Ask for fewer bars"));
		song->playSong();
		QVERIFY(pull("audio", {{"bars", QJsonArray{1, 1}}}).value("error").toString().contains("LMMS is playing"));
		song->stop();
	}

	void nothingIsChangedWhileAReadingIsMade()
	{
		QJsonObject answer;
		QVERIFY(m_surface->pull({{"sensor", "audio"}, {"args", QJsonObject{{"bars", QJsonArray{1, 2}}}}},
			[&answer](const QJsonObject& reading) { answer = reading; }).isEmpty());
		QVERIFY(m_surface->reading());
		const QJsonObject refused = m_surface->act({{"kind", "actuate"}, {"actuator", "add_track"},
			{"args", QJsonObject{{"type", "instrument"}}}});
		QCOMPARE(refused.value("ok").toBool(), false);
		QVERIFY(refused.value("error").toString().contains("making a reading"));
		QVERIFY(pull("audio", {{"bars", QJsonArray{1, 1}}}).value("error").toString().contains("rendering already"));
		QVERIFY(QTest::qWaitFor([&answer] { return !answer.isEmpty(); }, 30000));
		QVERIFY(answer.value("ok").toBool());
		QVERIFY(!m_surface->reading());
	}
};

QTEST_GUILESS_MAIN(AideSurfaceTest)
#include "AideSurfaceTest.moc"
