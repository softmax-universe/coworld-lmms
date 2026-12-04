/*
 * AideSurface.h - LMMS as a surface of a Softmax cogent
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

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <functional>

#include "lmms_export.h"

namespace softmax::aide {
class AideLink;
struct AideError;
}

namespace lmms
{

class JournallingObject;

//! What an actuator did or a sensor read: a value to tell the cogent, or why there is none.
struct AideOutcome
{
	bool ok = true;
	QJsonValue value;
	QString error;

	static AideOutcome done(const QJsonValue& value = QJsonObject()) { return {true, value, {}}; }
	static AideOutcome failed(const QString& why) { return {false, {}, why}; }
};

/*! LMMS as a surface of the user's cogent, over the AIDE relay.
 *
 *  The cogent cannot connect to a desktop program itself, so LMMS connects
 *  to the cogent's workspace and offers it two lists:
 *
 *  - sensors: what LMMS lets the cogent know. A sensor's value is pushed as a
 *    `surface.event` when it changes, no more often than its interval, and
 *    the cogent asks for one with a `surface.pull`, with arguments that say
 *    which part: what is too large to push, or made only when asked for.
 *  - actuators: what the cogent can do here. Each is called with a
 *    `surface.act` and answered with what it did.
 *
 *  A pull reads and an action changes: neither is ever sent as the other.
 *
 *  Both lists are pushed once on every connection. The parts of LMMS
 *  register theirs with `registerSensor` and `registerActuator`; nothing
 *  in this class knows what a track or a mixer is.
 *
 *  The wire format is in doc/aide.md.
 */
class LMMS_EXPORT AideSurface : public QObject
{
	Q_OBJECT
public:
	//! An actuator: applies `args` and says what it did.
	using Actuator = std::function<AideOutcome(const QJsonObject& args)>;
	//! A sensor that reports a state: returns the value it pushes now.
	using Sensor = std::function<QJsonValue()>;
	//! Takes the answer to one pull, now or later. Called once.
	using Answer = std::function<void(const AideOutcome& reading)>;
	//! Reads a sensor when the cogent asks: `args` say which part of it.
	using Reader = std::function<void(const QJsonObject& args, Answer answer)>;

	explicit AideSurface(QObject* parent = nullptr);
	~AideSurface() override;

	//! The surface of this process, or null before one is made.
	static AideSurface* inst() { return s_instance; }

	//! Connects to the cogent. Returns at once.
	void start();

	/*! Offers an actuator. `params` describes its arguments as a JSON Schema
	 *  object's `properties`; a numeric one gives `minimum`, `maximum` and
	 *  `multipleOf` where it has them, so a small model can pick a value. */
	void registerActuator(const QString& name, const QString& description, const QJsonObject& params,
		Actuator actuator);
	//! Offers a sensor that reports a state, pushed when `sensorChanged` names it.
	void registerSensor(const QString& name, const QString& description, int minIntervalMs, Sensor sensor,
		bool enabled = true);
	//! Offers a sensor that reports events, pushed in batches as `{events: [...]}`.
	void registerEventSensor(const QString& name, const QString& description, int minIntervalMs,
		bool enabled = true);
	/*! Lets the cogent pull the sensor `name` with arguments. `params`
	 *  describes them as an actuator's are described. Without a reader, a
	 *  pull of a sensor that reports a state answers with what it pushes. */
	void registerReader(const QString& name, const QJsonObject& params, Reader reader);
	//! Offers a sensor that is never pushed: its value is made when the cogent pulls it.
	void registerPulledSensor(const QString& name, const QString& description, const QJsonObject& params,
		Reader reader);

	//! The state the sensor reports has changed: push it when its interval allows.
	void sensorChanged(const QString& name);
	//! Something happened that an event sensor reports.
	void sensorEvent(const QString& name, const QJsonObject& event);
	//! Turns a sensor's pushes on or off, and sets how often they may come.
	bool configureSensor(const QString& name, bool enabled, int minIntervalMs = -1);
	bool sensorEnabled(const QString& name) const;

	//! Calls one actuator, as a `surface.act` does.
	AideOutcome actuate(const QString& name, const QJsonObject& args);
	//! Answers the `data` of a `surface.act`.
	QJsonObject act(const QJsonObject& data, QString* rejected = nullptr);
	//! True while an actuator runs: what changes now is the cogent's doing.
	bool cogentActing() const { return m_acting > 0; }

	/*! Answers the `data` of a `surface.pull`: `{sensor, args}` gets
	 *  `{ok: true, sensor, value}` or `{ok: false, sensor, error}` in
	 *  `answered`, now or when the reading is made. Returns why the data is
	 *  not a pull, and then answers nothing. */
	QString pull(const QJsonObject& data, std::function<void(const QJsonObject& answer)> answered);
	//! True while a reader is at work: what moves now is not the user's doing.
	bool reading() const { return m_reading > 0; }

	//! Both lists, as they are pushed on every connection.
	QJsonObject affordances() const;
	//! What a state sensor would push now.
	QJsonValue readSensor(const QString& name) const;
	//! What an event sensor has gathered and not pushed yet.
	QJsonArray pendingEvents(const QString& name) const;

	/*! Takes one page of the chat's history as `chat.history` answers it: the
	 *  newest page first, and each page oldest first. Returns the cursor of
	 *  the page before it. Returns nothing once the chat is whole: it has then
	 *  been told again from its start, with `chatCleared` and `chatMessage`. */
	QString takeHistory(const QJsonObject& page);

	//! Sends what the user typed to the cogent.
	void sendChat(const QString& text);
	QString status() const { return m_status; }
	bool connected() const;

signals:
	//! A sensor that reports a state has a new one to push.
	void sensorDue(const QString& name);
	//! A `surface.act` was applied, with this answer: what the sensors report may have changed.
	void acted(const QJsonObject& action, const QJsonObject& answer);
	//! A `surface.pull` was answered with this reading.
	void pulled(const QJsonObject& query, const QJsonObject& answer);
	void statusChanged(const QString& status);
	//! A message of the chat with the cogent, oldest first. `role` is `user` or `assistant`.
	void chatMessage(const QString& role, const QString& name, const QString& text);
	//! The chat is about to be told again from its start.
	void chatCleared();
	//! The cogent is working on what the user sent.
	void chatBusy(bool busy);

private:
	struct SensorEntry
	{
		QString name, description;
		Sensor read;         // Null for a sensor that reports events or is only pulled.
		Reader reader;       // Null for a sensor that takes no arguments.
		QJsonObject params;  // The reader's arguments.
		bool pushed = true;  // False for a sensor that is only pulled.
		QJsonArray events;   // What an event sensor has not pushed yet.
		int minIntervalMs = 1000;
		bool enabled = true, dirty = false, inFlight = false;
		qint64 pushedAt = 0, seq = 0;
	};
	struct ActuatorEntry
	{
		QString name, description;
		QJsonObject params;
		Actuator act;
	};

	void onBound();
	void onLost();
	void onNotified(const QString& name, const QJsonObject& params);
	void onRequested(const QString& id, const QString& name, const QJsonObject& params);
	void openSessions();
	void readHistory(const QString& before = {});
	void pushAffordances();
	void pump();
	void push(SensorEntry& sensor);
	void pushRefused(const QString& name, const softmax::aide::AideError& error);
	void setStatus(const QString& status);
	QJsonObject scope() const;

	static AideSurface* s_instance;

	softmax::aide::AideLink* m_link = nullptr;
	QString m_coworld, m_league, m_status;
	QString m_chatSession, m_surfaceSession;
	QString m_question;           // A clarification the cogent asked, to be answered by the next message.
	QJsonObject m_questionScope;
	QStringList m_sensorOrder, m_actuatorOrder;
	QHash<QString, SensorEntry> m_sensors;
	QHash<QString, ActuatorEntry> m_actuators;
	QList<QJsonArray> m_history;  // The pages of the chat read so far, the oldest first.
	bool m_offered = false;       // The lists reached the cogent on this connection.
	bool m_offering = false;
	qint64 m_holdUntil = 0;       // No pushes before this: the cogent refused the last.
	int m_acting = 0;
	int m_reading = 0;
	quint64 m_connection = 0;     // Counts bindings: a reading is answered on the connection that asked.
	int m_busy = 0;
	QTimer m_pump;
};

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

} // namespace lmms

#endif // LMMS_AIDE_SURFACE_H
