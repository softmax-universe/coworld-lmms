/*
 * AideSurface.h - what LMMS offers the user's cogent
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

#ifndef LMMS_AIDE_SURFACE_H
#define LMMS_AIDE_SURFACE_H

#include <QJsonObject>
#include <QObject>
#include <functional>
#include <optional>

#include "lmms_export.h"
#include "softmax_aide/Aide.h"

namespace lmms
{

class Track;

using softmax::aide::AideReply;
using softmax::aide::AideResult;
using softmax::aide::AideSubscribe;

/*! LMMS as an app of the user's cogent, over AIDE 2.
 *
 *  The link, the registration, subscriptions, the chat and everything else
 *  on the wire are the AIDE SDK's (`aide()`). This class holds what is
 *  LMMS's: who LMMS says it is, the guide, and two rules of its own that
 *  every actuator and sensor here follows.
 *
 *  - What changes while an actuator runs is the cogent's doing, not the
 *    user's (`cogentActing`), and the sensors are told to look again
 *    afterwards (`changed`). A motion an actuator started goes on after its
 *    answer, makes each of its steps with `changeAsCogent`, and ends when
 *    the user takes what it moves (`userEdits`).
 *  - A reading that takes time is a render, which plays the song where
 *    nobody hears it: until it has answered, nothing is changed (an actuator
 *    is refused as `busy`) and what moves is not news (`reading`).
 *
 *  The parts of LMMS add what they have with `addSensor` and `addActuator`;
 *  nothing in this class knows what a track or a mixer is.
 */
class LMMS_EXPORT AideSurface : public QObject
{
	Q_OBJECT
public:
	//! Applies `args` and says what it did, or refuses.
	using Actuator = std::function<AideResult(const QJsonObject& args)>;
	//! Reads a sensor when the cogent pulls it, and replies now or later: `args` say which part.
	using Reader = std::function<void(const QJsonObject& args, AideReply reply)>;

	explicit AideSurface(QObject* parent = nullptr);

	//! Connects to the cogent once the event loop runs. Call it when LMMS has made or loaded its first project.
	void start();

	//! The link to the cogent: its connection, its chat, and `sensorChanged` and `sensorEvent`.
	softmax::aide::Aide* aide() const { return m_aide; }

	/*! Offers an actuator. `properties` are its arguments as a JSON Schema
	 *  object's `properties`; one marked `"optional": true` need not be given.
	 *  A numeric one gives `minimum`, `maximum` and `multipleOf` where it has
	 *  them. */
	void addActuator(const QString& name, const QString& description, const QJsonObject& properties, Actuator run);
	/*! Offers a sensor: with `subscribe` the cogent can watch it, with
	 *  `reader` it can pull it, with arguments described as an actuator's are. */
	void addSensor(const QString& name, const QString& description, const std::optional<AideSubscribe>& subscribe,
		const QJsonObject& pullProperties = {}, Reader reader = {});

	//! True while an actuator runs: what changes now is the cogent's doing.
	bool cogentActing() const { return m_acting > 0; }
	//! Changes the object with this id as the cogent's doing and no actuator's answer: one step of a motion
	//! an actuator started.
	void changeAsCogent(qint64 object, const std::function<void()>& change);
	//! True while a reader is at work: what moves now is not the user's doing.
	bool reading() const { return m_reading > 0; }

signals:
	//! An actuator ran: anything the sensors report may have changed.
	void changed();
	//! A step of a motion changed the object with this id, and nothing else.
	void moved(qint64 object);
	//! The user starts to edit the object with this id. Said by what watches the user's edits, in AideSensors.cpp.
	void userEdits(qint64 object);
	//! An actuator ran, with this outcome.
	void acted(const QString& actuator, const QJsonObject& args, const softmax::aide::AideResult& result);
	//! A pull was answered with this reading.
	void pulled(const QString& sensor, const QJsonObject& args, const softmax::aide::AideResult& result);

private:
	softmax::aide::Aide* m_aide;
	int m_acting = 0;
	int m_reading = 0;
};

//! Refusals, as an actuator or a reader returns them: the arguments are not what it takes, or it did not work.
inline AideResult aideInvalid(const QString& why) { return AideResult::refused("invalid", why); }
inline AideResult aideFailed(const QString& why) { return AideResult::refused("failed", why); }
//! Not now: LMMS is doing something this would disturb. Worth sending again.
inline AideResult aideBusy(const QString& why) { return AideResult::refused("busy", why, {{"retry_after_ms", 1000}}); }

//! Registers what LMMS lets the cogent see: the project, the transport, the
//! user's edits, the mixer's levels and the library. In AideSensors.cpp.
void registerAideSensors(AideSurface& surface);
//! Registers what LMMS lets the cogent hear: a rendered clip of some bars of
//! one mixer channel. In AideAudio.cpp, called by `registerAideSensors`.
void registerAideAudio(AideSurface& surface);
//! Registers what the user has in front of them: the open windows and what is
//! selected in them. Nothing without LMMS's window. In AideView.cpp.
void registerAideView(AideSurface& surface);
//! Registers what LMMS lets the cogent do. In AideActuators.cpp.
void registerAideActuators(AideSurface& surface);
//! Removes a track as the user does from its menu: its row in the editor goes with it. In AideActuators.cpp.
void aideRemoveTrack(Track* track);
//! Moves a track of the song to this place among its tracks, with its row in the window. In AideActuators.cpp.
void aideMoveTrack(Track* track, int index);
//! Registers what the cogent does over time, for the user to hear: a control
//! moved from one value to another, notes held. In AideMotion.cpp, called by
//! `registerAideActuators`.
void registerAideMotion(AideSurface& surface);
//! Registers how the cogent shows the user something: a window brought to the
//! front, a mark drawn around a control, a clip or a tool. Nothing without
//! LMMS's window. In AidePoint.cpp, called by `registerAideView`.
void registerAidePointing(AideSurface& surface);

} // namespace lmms

#endif // LMMS_AIDE_SURFACE_H
