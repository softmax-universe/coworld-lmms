/*
 * AideSensors.cpp - what LMMS lets the cogent see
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

#include <QHash>
#include <QTimer>

#include "AideDescribe.h"
#include "AideSurface.h"
#include "AutomatableModel.h"
#include "Engine.h"
#include "Mixer.h"
#include "PatternStore.h"
#include "ProjectJournal.h"
#include "Song.h"

namespace lmms
{

namespace
{

/*! Turns what happens in LMMS into sensor pushes.
 *
 *  The user's actions come from the project journal. LMMS takes an undo
 *  checkpoint of an object just before each deliberate edit of it, whatever
 *  widget, shortcut or menu the edit came from, so a checkpoint is one
 *  action of the user's in the program's own terms. What the cogent's
 *  actuators change is checkpointed too, and left out here.
 */
class AideWatcher : public QObject
{
public:
	explicit AideWatcher(AideSurface& surface) :
		QObject(&surface),
		m_surface(surface)
	{
		Engine::projectJournal()->setCheckPointObserver([this](JournallingObject* object) { checkPointed(object); });
		Song* song = Engine::getSong();
		// A reading the cogent pulled may play the song where nobody hears it:
		// what moves then is not news.
		const auto changed = [this] { if (!m_surface.reading()) { m_surface.sensorChanged("project"); } };
		const auto moved = [this] { if (!m_surface.reading()) { m_surface.sensorChanged("transport"); } };
		connect(song, &Song::projectLoaded, this, [this] {
			// Every id is new: nothing seen before the load is worth telling.
			m_edited.clear();
			m_watched.clear();
			m_surface.sensorChanged("project");
		});
		// Not every actuator leaves a checkpoint: the mixer and the transport have none.
		connect(&m_surface, &AideSurface::acted, this, [this] {
			m_surface.sensorChanged("project");
			m_surface.sensorChanged("transport");
			// What the cogent changed of an object the user has just edited is not the user's doing.
			lookAgain();
		});
		connect(song, &TrackContainer::trackAdded, this, changed);
		connect(song, &TrackContainer::trackRemoved, this, changed);
		connect(Engine::patternStore(), &TrackContainer::trackAdded, this, changed);
		connect(Engine::patternStore(), &TrackContainer::trackRemoved, this, changed);
		connect(song, &Song::tempoChanged, this, changed);
		connect(song, &Song::playbackStateChanged, this, moved);
		connect(song, &Song::playbackPositionJumped, this, moved);
		connect(song, &Song::stopped, this, moved);
		m_timer.setInterval(TickMs);
		connect(&m_timer, &QTimer::timeout, this, &AideWatcher::flush);
		m_timer.start();
	}

	~AideWatcher() override
	{
		if (Engine::projectJournal()) { Engine::projectJournal()->setCheckPointObserver({}); }
	}

private:
	// How often the user's edits are gathered, and for how many ticks a control is watched after it last moved.
	static constexpr int TickMs = 250;
	static constexpr int TicksPerSecond = 1000 / TickMs;
	static constexpr int TicksWatched = 3 * TicksPerSecond;

	struct Edit
	{
		bool control = false;
		float before = 0;
		QString kind;
	};
	// What the user was last told of an object they may still be changing.
	struct Watch
	{
		bool control = false;
		float reported = 0;      // A control's value.
		QJsonObject described;   // Anything else, as it was told.
		int ticksLeft = 0;
	};

	// Called before the object changes.
	void checkPointed(JournallingObject* object)
	{
		m_surface.sensorChanged("project");
		if (m_surface.cogentActing() || Engine::getSong()->isLoadingProject()) { return; }
		const auto id = object->id();
		if (m_edited.contains(id)) { return; }
		Edit edit;
		edit.kind = object->nodeName();
		if (auto* control = dynamic_cast<AutomatableModel*>(object))
		{
			edit.control = true;
			edit.before = control->value<float>();
		}
		m_edited.insert(id, edit);
	}

	void report(const QJsonObject& described, const char* change, const float* before)
	{
		QJsonObject event{{"change", change}, {"object", described}};
		if (before) { event.insert("before", *before); }
		m_surface.sensorEvent("user_action", event);
	}

	// Takes every watched object as it is now for what the user was told of it.
	void lookAgain()
	{
		ProjectJournal* journal = Engine::projectJournal();
		for (auto watch = m_watched.begin(); watch != m_watched.end(); ++watch)
		{
			JournallingObject* object = journal->journallingObject(watch.key());
			if (!object) { continue; }
			auto* control = dynamic_cast<AutomatableModel*>(object);
			if (watch->control && control) { watch->reported = control->value<float>(); }
			else if (!watch->control) { watch->described = aide::describeObject(object); }
		}
	}

	// Four times a second: says what became of each object the user started to edit.
	void flush()
	{
		ProjectJournal* journal = Engine::projectJournal();
		for (auto edit = m_edited.constBegin(); edit != m_edited.constEnd(); ++edit)
		{
			JournallingObject* object = journal->journallingObject(edit.key());
			if (!object)
			{
				m_watched.remove(edit.key());
				m_surface.sensorEvent("user_action", {{"change", "removed"},
					{"object", QJsonObject{{"id", static_cast<qint64>(edit.key())}, {"kind", edit->kind}}}});
				continue;
			}
			// LMMS checkpoints an object when an edit of it starts. A knob then moves for as
			// long as the user holds it, and a clip for as long as they drag it, so the
			// object is watched until it rests and told again each time it has changed.
			auto* control = dynamic_cast<AutomatableModel*>(object);
			if (edit->control && control)
			{
				const float value = control->value<float>();
				if (value != edit->before) { report(aide::describeObject(object), "set", &edit->before); }
				m_watched.insert(edit.key(), {true, value, {}, TicksWatched});
			}
			else if (!edit->control)
			{
				const QJsonObject described = aide::describeObject(object);
				report(described, "edited", nullptr);
				m_watched.insert(edit.key(), {false, 0, described, TicksWatched});
			}
		}
		m_edited.clear();
		for (auto watch = m_watched.begin(); watch != m_watched.end();)
		{
			JournallingObject* object = journal->journallingObject(watch.key());
			auto* control = dynamic_cast<AutomatableModel*>(object);
			if (!object || (watch->control && (!control || control->isAutomatedOrControlled())))
			{
				watch = m_watched.erase(watch);
				continue;
			}
			bool changed = false;
			if (watch->control)
			{
				const float value = control->value<float>();
				changed = value != watch->reported;
				if (changed)
				{
					report(aide::describeObject(object), "set", &watch->reported);
					watch->reported = value;
				}
			}
			else
			{
				const QJsonObject described = aide::describeObject(object);
				changed = described != watch->described;
				if (changed)
				{
					report(described, "edited", nullptr);
					watch->described = described;
				}
			}
			if (changed)
			{
				watch->ticksLeft = TicksWatched;
				// The checkpoint said so when the edit started; this is how it went on.
				m_surface.sensorChanged("project");
			}
			else if (--watch->ticksLeft <= 0)
			{
				watch = m_watched.erase(watch);
				continue;
			}
			++watch;
		}
		if (Engine::getSong()->isPlaying() && !m_surface.reading())
		{
			// The position moves all the time: once a second says where it is. A cogent that
			// wants it at one moment pulls it.
			if (++m_tick % TicksPerSecond == 0) { m_surface.sensorChanged("transport"); }
			// The levels are held to their own interval, which the cogent sets.
			m_surface.sensorChanged("levels");
		}
	}

	AideSurface& m_surface;
	QHash<jo_id_t, Edit> m_edited;
	QHash<jo_id_t, Watch> m_watched;
	int m_tick = 0;
	QTimer m_timer;
};

// The loudest sample of each mixer channel since the mixer's own meters last
// read it, as a fraction of full scale.
QJsonValue levels()
{
	Mixer* mixer = Engine::mixer();
	QJsonArray channels;
	for (int index = 0; index < mixer->numChannels(); ++index)
	{
		MixerChannel* channel = mixer->mixerChannel(index);
		channels.append(QJsonObject{{"index", index}, {"name", channel->m_name},
			{"left", QString::number(channel->m_peakLeft, 'g', 4).toDouble()},
			{"right", QString::number(channel->m_peakRight, 'g', 4).toDouble()}});
	}
	return QJsonObject{{"playing", Engine::getSong()->isPlaying()}, {"channels", channels}};
}

} // namespace

void registerAideSensors(AideSurface& surface)
{
	surface.registerSensor("project",
		"The project. Pushed as an outline when a connection opens and again after any change, by the user or by "
		"you: tempo and time signature, every track with its `id`, name, instrument and how many clips it has, "
		"the pattern editor's tracks, and the mixer's channels with their volume, mute, solo and sends. Pull it "
		"for the rest: every control of a track, instrument or effect, with an `id` to set it by and its `min`, "
		"`max` and `step`, and every clip with its notes, sample or automation points. A pull's arguments say "
		"which part, so that the answer stays small.",
		250, [] { return QJsonValue(aide::describeProject(AideDetail::Outline)); });
	surface.registerReader("project",
		{
			{"track", QJsonObject{{"type", "integer"},
				{"description", "The id of one track: the answer is that track alone."}}},
			{"clip", QJsonObject{{"type", "integer"},
				{"description", "The id of one clip: the answer is that clip alone, with the track it is on."}}},
			{"mixer_channel", QJsonObject{{"type", "integer"}, {"minimum", 0},
				{"description", "The index of one mixer channel, 0 for the master: the answer is that channel alone."}}},
			{"bars", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "integer"}, {"minimum", 1}}},
				{"minItems", 2}, {"maxItems", 2},
				{"description", "`[first, last]`, counted from 1: only the clips, notes and automation points in "
					"those bars of the song. The pattern editor's tracks are not in song time and stay whole."}}},
			{"detail", QJsonObject{{"type", "string"},
				{"enum", QJsonArray{"everything", "no_notes", "no_controls", "outline"}},
				{"description", "How much to say. `everything` is the default. `no_notes` counts a clip's notes "
					"and points without listing them, `no_controls` also names instruments and effects without "
					"their controls, and `outline` is what the push holds."}}},
		},
		[](const QJsonObject& args, AideSurface::Answer answer) {
			QString error;
			const QJsonValue part = aide::describeProjectPart(args, error);
			answer(part.isObject() ? AideOutcome::done(part) : AideOutcome::failed(error));
		});
	surface.registerSensor("transport",
		"Playback: whether it is playing, in which mode, and the position in ticks. Sent when playback starts, "
		"stops or jumps, and once a second while it plays.",
		250, [] { return QJsonValue(aide::describeTransport()); });
	surface.registerEventSensor("user_action",
		"What the user just did, as edits of the project and not as keys or clicks: `{change, object, before}`. "
		"`change` is `set` for a control (with the value `before`), `edited` for a clip, track or anything else "
		"(with what it is now), or `removed`. A control the user is still moving is reported again as it moves, as "
		"often as four times a second. Your own actions are not reported here.",
		250);
	surface.registerSensor("levels",
		"The peak level of every mixer channel, master first, as a fraction of full scale, once a second while "
		"the project plays. Off until `configure_sensor` turns it on, which can also make it as often as four "
		"times a second. It says how loud a channel is, not what it sounds like.",
		1000, levels, false);
	surface.registerSensor("library",
		"What this copy of LMMS has to build with: instrument and effect plugins, and the sample and preset files "
		"that came with it. Sent once per connection.",
		1000, [] { return QJsonValue(aide::describeLibrary()); });
	registerAideAudio(surface);
	new AideWatcher(surface);
}

} // namespace lmms
