/*
 * AideMotion.cpp - what the cogent does over time, for the user to hear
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

#include <cmath>

#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QTimer>

#include "AideDescribe.h"
#include "AideSurface.h"
#include "AutomatableModel.h"
#include "ComboBoxModel.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Piano.h"
#include "ProjectJournal.h"

namespace lmms
{

namespace
{

/*! Moves controls and holds notes after the actuator that asked has answered.
 *
 *  One `act` sets one value. To show the user what a knob does the value must
 *  move while they listen, more smoothly than requests over a relay arrive,
 *  so LMMS moves it itself: the cogent says from where to where and how long.
 */
class AideMotion : public QObject
{
public:
	explicit AideMotion(AideSurface& surface) :
		QObject(&surface),
		m_surface(surface)
	{
		m_timer.setInterval(StepMs);
		connect(&m_timer, &QTimer::timeout, this, &AideMotion::step);
		// The user's hand on a knob ends its motion at once, before the knob has moved under it.
		connect(&surface, &AideSurface::userEdits, this, [this](qint64 object) { m_sweeps.remove(static_cast<jo_id_t>(object)); });
	}

	AideResult sweep(const QJsonObject& args)
	{
		auto* control = dynamic_cast<AutomatableModel*>(aide::objectOf(args.value("id")));
		if (!control)
		{
			return aideInvalid("`id` must be the id of a control in the project as the `project` sensor last reported it.");
		}
		if (dynamic_cast<BoolModel*>(control) || dynamic_cast<ComboBoxModel*>(control))
		{
			return aideInvalid("Only a number can be moved: a switch or a list is set with `set_control`.");
		}
		if (control->isAutomatedOrControlled())
		{
			return aideFailed("An automation clip or a controller moves this control already.");
		}
		const float least = control->minValue<float>(), most = control->maxValue<float>();
		const auto within = [&](const char* key, float fallback, float& value, AideResult& error) {
			const QJsonValue given = args.value(key);
			if (given.isUndefined()) { value = fallback; return true; }
			value = static_cast<float>(given.toDouble());
			if (given.isDouble() && value >= least && value <= most) { return true; }
			error = aideInvalid(QString("`%1` must be a number between this control's min %2 and max %3.")
				.arg(key).arg(least).arg(most));
			return false;
		};
		AideResult error;
		Sweep sweep;
		if (!args.contains("to")) { return aideInvalid("`to` is the value to move the control to."); }
		if (!within("from", control->value<float>(), sweep.from, error) || !within("to", 0, sweep.to, error)) { return error; }
		sweep.from = aide::onGrid(control, sweep.from);
		sweep.to = aide::onGrid(control, sweep.to);
		const double seconds = args.value("seconds").toDouble();
		if (!(seconds >= LeastSeconds && seconds <= MostSeconds))
		{
			return aideInvalid(QString("`seconds` is how long one pass takes, between %1 and %2.").arg(LeastSeconds).arg(MostSeconds));
		}
		sweep.passes = args.value("passes").toInt(1);
		if (sweep.passes < 1 || sweep.passes > MostPasses)
		{
			return aideInvalid(QString("`passes` is a whole number between 1 and %1.").arg(MostPasses));
		}
		const auto id = control->id();
		if (!m_sweeps.contains(id) && m_sweeps.size() >= MostAtOnce)
		{
			return aideBusy(QString("%1 controls are moving already.").arg(MostAtOnce));
		}
		sweep.passMs = static_cast<qint64>(seconds * 1000);
		// A knob the user has given a logarithmic scale, or a plugin's port that has one, is moved along its
		// travel and not its value, which is how it moves under the user's hand. Where LMMS's own conversion
		// does not come back to the ends it was given, the value itself is moved.
		sweep.fromTravel = control->inverseScaledValue(sweep.from);
		sweep.toTravel = control->inverseScaledValue(sweep.to);
		const float slack = (most - least) / 1000;
		sweep.alongTravel = control->isScaleLogarithmic()
			&& std::abs(control->scaledValue(sweep.fromTravel) - sweep.from) <= slack
			&& std::abs(control->scaledValue(sweep.toTravel) - sweep.to) <= slack;
		// One undo puts the control back where it was before the motion.
		control->addJournalCheckPoint();
		sweep.last = moved(control, sweep.from);
		sweep.clock.start();
		m_sweeps.insert(id, sweep);
		m_timer.start();
		const float rests = sweep.passes % 2 ? sweep.to : sweep.from;
		return AideResult(QJsonObject{{"control", aide::describeObject(control)}, {"from", sweep.from}, {"to", sweep.to},
			{"seconds", seconds}, {"passes", sweep.passes}, {"moves_for_ms", sweep.passMs * sweep.passes},
			{"rests_at", rests}});
	}

	AideResult play(const QJsonObject& args)
	{
		auto* track = dynamic_cast<InstrumentTrack*>(aide::objectOf(args.value("track")));
		if (!track) { return aideInvalid("`track` must be the id of an instrument track in the project."); }
		const QJsonArray keys = args.value("keys").toArray();
		if (keys.isEmpty() || keys.size() > MostKeys)
		{
			return aideInvalid(QString("`keys` is a list of 1 to %1 MIDI key numbers, 60 for middle C.").arg(MostKeys));
		}
		for (const QJsonValue key : keys)
		{
			if (!key.isDouble() || key.toInt(-1) < 0 || key.toInt() >= NumKeys)
			{
				return aideInvalid(QString("A key is a MIDI key number from 0 to %1.").arg(NumKeys - 1));
			}
		}
		const double seconds = args.value("seconds").toDouble(1);
		if (!(seconds >= LeastSeconds && seconds <= MostSeconds))
		{
			return aideInvalid(QString("`seconds` is how long the keys are held, between %1 and %2.").arg(LeastSeconds).arg(MostSeconds));
		}
		const int velocity = args.value("velocity").toInt(100);
		if (velocity < 1 || velocity > 127) { return aideInvalid("`velocity` is a whole number from 1 to 127."); }
		const auto id = track->id();
		for (const QJsonValue each : keys)
		{
			const int key = each.toInt();
			// A key pressed again while it is held is held for as long as the newest press says: each press has
			// a number of its own, and only the newest lets the key go.
			const quint64 press = ++m_pressed;
			m_presses[{id, key}] = press;
			track->pianoModel()->handleKeyPress(key, velocity);
			QTimer::singleShot(static_cast<int>(seconds * 1000), this, [this, id, key, press] {
				if (m_presses.value({id, key}) != press) { return; }
				m_presses.remove({id, key});
				auto* held = dynamic_cast<InstrumentTrack*>(Engine::projectJournal()->journallingObject(id));
				if (held) { held->pianoModel()->handleKeyRelease(key); }
			});
		}
		return AideResult(QJsonObject{{"track", QJsonObject{{"id", aide::idOf(track)}, {"name", track->name()}}},
			{"keys", keys}, {"velocity", velocity}, {"seconds", seconds}});
	}

private:
	// How often a moving control is set: often enough that the ear hears a glide and the eye a turning knob.
	static constexpr int StepMs = 33;
	static constexpr double LeastSeconds = 0.1, MostSeconds = 60;
	static constexpr int MostPasses = 40, MostAtOnce = 8, MostKeys = 8;

	struct Sweep
	{
		float from = 0, to = 0;
		float fromTravel = 0, toTravel = 0;
		bool alongTravel = false;
		qint64 passMs = 0;
		int passes = 1;
		float last = 0; //!< The value this motion last gave the control.
		QElapsedTimer clock;
	};

	// Where a sweep has its control after `ms`, and whether it is over.
	static float valueAt(const AutomatableModel* control, const Sweep& sweep, qint64 ms, bool& over)
	{
		const qint64 pass = ms / sweep.passMs;
		over = pass >= sweep.passes;
		if (over) { return sweep.passes % 2 ? sweep.to : sweep.from; }
		float along = static_cast<float>(ms - pass * sweep.passMs) / sweep.passMs;
		// Every second pass goes back.
		if (pass % 2) { along = 1 - along; }
		const float value = sweep.alongTravel
			? control->scaledValue(sweep.fromTravel + (sweep.toTravel - sweep.fromTravel) * along)
			: sweep.from + (sweep.to - sweep.from) * along;
		return aide::onGrid(control, qBound(qMin(sweep.from, sweep.to), value, qMax(sweep.from, sweep.to)));
	}

	// Sets a control as one step of a motion, and returns the value it took. LMMS takes an undo checkpoint
	// each time a control is set: a motion is one change to undo, and not thirty a second.
	static float moved(AutomatableModel* control, float value)
	{
		const bool journalled = control->testAndSetJournalling(false);
		control->setValue(value);
		control->setJournalling(journalled);
		return control->value<float>();
	}

	// Makes one step of a sweep. False when the sweep is over.
	bool advance(jo_id_t id, Sweep& sweep)
	{
		auto* control = dynamic_cast<AutomatableModel*>(Engine::projectJournal()->journallingObject(id));
		// A control that is no longer where this motion put it has been moved by an undo or by another
		// action: theirs is the last word, and the motion ends.
		if (!control || control->value<float>() != sweep.last || control->isAutomatedOrControlled()) { return false; }
		bool over = false;
		sweep.last = moved(control, valueAt(control, sweep, sweep.clock.elapsed(), over));
		return !over;
	}

	void step()
	{
		// A reading the cogent pulled is a render of the song as it is: nothing moves under it.
		if (m_surface.reading()) { return; }
		for (auto sweep = m_sweeps.begin(); sweep != m_sweeps.end();)
		{
			bool goesOn = false;
			m_surface.changeAsCogent(static_cast<qint64>(sweep.key()), [&] { goesOn = advance(sweep.key(), *sweep); });
			if (goesOn) { ++sweep; }
			else { sweep = m_sweeps.erase(sweep); }
		}
		if (m_sweeps.isEmpty()) { m_timer.stop(); }
	}

	AideSurface& m_surface;
	QHash<jo_id_t, Sweep> m_sweeps;
	QHash<QPair<jo_id_t, int>, quint64> m_presses; //!< The newest press of each key that is held.
	quint64 m_pressed = 0;
	QTimer m_timer;
};

} // namespace

void registerAideMotion(AideSurface& surface)
{
	auto* motion = new AideMotion(surface);
	surface.addActuator("sweep_control",
		"Moves one control smoothly from one value to another while the user listens and watches the knob turn: "
		"how you show what a control does to the sound. LMMS makes the motion itself, about thirty steps a second, "
		"and answers at once; the motion then runs for `seconds` times `passes`. Every second pass goes back, so "
		"two passes end where they began and leave the sound as it was. The control must be a number (not a "
		"switch or a list) that no automation moves. Something must be sounding for the user to hear it: start "
		"playback with `transport`, or hold notes with `play_notes`. A motion ends early when the user takes the "
		"control, and when you `set_control` it to another value or `sweep_control` it again. It stands still while a "
		"pull of `audio` renders. One undo puts the control back where it was.",
		{
			{"id", QJsonObject{{"type", "integer"}, {"description", "The control's id."}}},
			{"to", QJsonObject{{"type", "number"}, {"description", "The value to move to, within the control's `min` and `max`."}}},
			{"from", QJsonObject{{"type", "number"}, {"optional", true},
				{"description", "The value to start from. Without it, where the control is now."}}},
			{"seconds", QJsonObject{{"type", "number"}, {"minimum", 0.1}, {"maximum", 60},
				{"description", "How long one pass from `from` to `to` takes. Two to four seconds lets the ear follow."}}},
			{"passes", QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 40}, {"optional", true},
				{"description", "How many passes, 1 without it. An odd number ends at `to`, an even number back at `from`."}}},
		},
		[motion](const QJsonObject& args) { return motion->sweep(args); });
	surface.addActuator("play_notes",
		"Sounds notes on an instrument track now, as holding keys on its piano does, so the user hears the "
		"instrument as it is set at this moment. Nothing is written into the project. Use it to let the user hear "
		"a sound while you `sweep_control` one of its controls, or to demonstrate a note or a chord. It answers at "
		"once and the keys are let go after `seconds`.",
		{
			{"track", QJsonObject{{"type", "integer"}, {"description", "The id of an instrument track."}}},
			{"keys", QJsonObject{{"type", "array"}, {"minItems", 1}, {"maxItems", 8},
				{"items", QJsonObject{{"type", "integer"}, {"minimum", 0}, {"maximum", NumKeys - 1}}},
				{"description", "MIDI key numbers, 60 for middle C. Several make a chord."}}},
			{"seconds", QJsonObject{{"type", "number"}, {"minimum", 0.1}, {"maximum", 60}, {"optional", true},
				{"description", "How long the keys are held, 1 without it."}}},
			{"velocity", QJsonObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 127}, {"optional", true},
				{"description", "How hard the keys are struck, 100 without it."}}},
		},
		[motion](const QJsonObject& args) { return motion->play(args); });
}

} // namespace lmms
