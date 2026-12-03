/*
 * AideSurface.cpp - LMMS as a surface of a Softmax cogent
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

#include "AideSurface.h"

#include <exception>

#include <QDateTime>
#include <QUuid>

#include "ConfigManager.h"
#include "softmax_aide/AideLink.h"

namespace lmms
{

using softmax::aide::AideError;
using softmax::aide::AideLink;
using softmax::aide::AideScope;

namespace
{

// What the cogent's agents are told about this program. The lists of sensors
// and actuators are not here: they are pushed as an event, because they
// depend on the plugins this copy of LMMS has.
const char* const Guide = R"(This client is LMMS, a digital audio workstation (DAW) on the user's desktop, with a chat panel in which the user writes to you. The user makes music in it and you make it with them: you can see the whole project, see what the user does, and change anything a person at the mouse could.

LMMS is a surface. It opens a `surface` session and pushes `surface.event`s; it takes `surface.act`. A policy with `on: "surface.event"` receives the events, and a policy acts with `aide act`.

Events, in `data`:
- `{"kind": "affordances", "sensors": [...], "actuators": [...]}`: everything LMMS reports and everything you can do in it, sent once per connection. Each actuator has `name`, `description` and `params` (JSON Schema properties). Keep it: it is the reference for every action.
- `{"kind": "sensor", "sensor": NAME, "seq": N, "value": ...}`: one sensor's value. `project` is the whole project: tracks, instruments, clips and notes, the mixer, every effect, and every control with its `id`, `value`, `min`, `max` and `step`. `user_action` is what the user just did, as edits (not keys or clicks). `transport` is playback. `library` is the instruments, effects, samples and presets installed. `levels` is the mixer's peak levels, off until you turn it on with the `configure_sensor` actuator.

Actions, as the JSON given to `aide act`:
- `{"kind": "actuate", "actuator": NAME, "args": {...}}`, answered `{"ok": true, "result": ...}` or `{"ok": false, "error": "..."}`.
- `{"kind": "actuate", "actions": [{"actuator": NAME, "args": {...}}, ...]}` applies several in order and stops at the first that fails.

Everything is addressed by the `id` the `project` sensor gives it. Ids last until the project is closed. Time is in ticks: 48 to a quarter note, 12 to a sixteenth, 192 to a 4/4 bar. Keys are MIDI numbers, 60 is middle C.

Most decisions here are one number on a fixed grid: a control between its `min` and `max` in steps of `step`, a note's velocity, which of sixteen steps of a bar are on. Make those with a decision model: a small fast model called once per decision (in a policy, `aide complete --model`), given the control's range and step and what the user asked for, answering with one value. Keep the slow agent for what to build and why. Everything the user does can be undone by them, and so can everything you do: LMMS takes an undo checkpoint for each action.

The user reads your chat messages in LMMS's chat panel as plain text. Say what you changed in a sentence; do not paste JSON at them.)";

qint64 now()
{
	return QDateTime::currentMSecsSinceEpoch();
}

// The text of a chat message, whose content is a string or a list of parts.
QString textOf(const QJsonValue& content)
{
	if (content.isString()) { return content.toString(); }
	QStringList parts;
	for (const QJsonValue part : content.toArray())
	{
		const QString text = part.toObject().value("text").toString();
		if (!text.isEmpty()) { parts.append(text); }
	}
	return parts.join("\n");
}

// The request id that opened a session before, or a new one that is kept.
// The id is the session's identity, so the same chat is there after a restart.
QString openIdOf(const QString& kind, const QString& coworld)
{
	QString attribute = kind;
	for (const QChar character : coworld)
	{
		attribute.append(character.isLetterOrNumber() ? character : QChar('_'));
	}
	QString id = ConfigManager::inst()->value("aide", attribute);
	if (QUuid::fromString(id).isNull())
	{
		id = AideLink::newRequestId();
		ConfigManager::inst()->setValue("aide", attribute, id);
	}
	return id;
}

} // namespace

AideSurface* AideSurface::s_instance = nullptr;

AideSurface::AideSurface(QObject* parent) :
	QObject(parent),
	m_coworld(qEnvironmentVariable("AIDE_COWORLD")),
	m_league(qEnvironmentVariable("AIDE_LEAGUE")),
	m_status(tr("Not connected to a cogent."))
{
	s_instance = this;
	m_pump.setInterval(250);
	connect(&m_pump, &QTimer::timeout, this, &AideSurface::pump);
}

AideSurface::~AideSurface()
{
	if (s_instance == this) { s_instance = nullptr; }
}

void AideSurface::start()
{
	if (m_link) { return; }
	const QString server = softmax::aide::softmaxServer();
	// The credential `softmax login` saved, as every Softmax client uses it.
	m_link = new AideLink(softmax::aide::softmaxCredential(server), server,
		qEnvironmentVariable("AIDE_WORKSPACE_ID"), this);
	connect(m_link, &AideLink::statusChanged, this, &AideSurface::setStatus);
	connect(m_link, &AideLink::bound, this, &AideSurface::onBound);
	connect(m_link, &AideLink::lost, this, &AideSurface::onLost);
	connect(m_link, &AideLink::notified, this, &AideSurface::onNotified);
	connect(m_link, &AideLink::requested, this, &AideSurface::onRequested);
	setStatus(m_link->status());
	// Once the event loop runs: by then LMMS has made or loaded its first project.
	QTimer::singleShot(0, this, [this] {
		m_link->open();
		m_pump.start();
	});
}

bool AideSurface::connected() const
{
	return m_link && m_link->isBound();
}

void AideSurface::setStatus(const QString& status)
{
	if (status == m_status) { return; }
	m_status = status;
	emit statusChanged(m_status);
}

QJsonObject AideSurface::scope() const
{
	return AideScope{m_coworld, m_league}.toJson();
}

void AideSurface::registerActuator(const QString& name, const QString& description, const QJsonObject& params,
	Actuator actuator)
{
	if (!m_actuators.contains(name)) { m_actuatorOrder.append(name); }
	m_actuators.insert(name, {name, description, params, std::move(actuator)});
	m_offered = false;
}

void AideSurface::registerSensor(const QString& name, const QString& description, int minIntervalMs, Sensor sensor,
	bool enabled)
{
	if (!m_sensors.contains(name)) { m_sensorOrder.append(name); }
	SensorEntry entry;
	entry.name = name;
	entry.description = description;
	entry.read = std::move(sensor);
	entry.minIntervalMs = minIntervalMs;
	entry.enabled = enabled;
	entry.dirty = true;
	m_sensors.insert(name, entry);
	m_offered = false;
}

void AideSurface::registerEventSensor(const QString& name, const QString& description, int minIntervalMs, bool enabled)
{
	registerSensor(name, description, minIntervalMs, nullptr, enabled);
	m_sensors[name].dirty = false;
}

void AideSurface::sensorChanged(const QString& name)
{
	const auto sensor = m_sensors.find(name);
	if (sensor != m_sensors.end() && sensor->read) { sensor->dirty = true; }
}

void AideSurface::sensorEvent(const QString& name, const QJsonObject& event)
{
	const auto sensor = m_sensors.find(name);
	if (sensor == m_sensors.end() || sensor->read || !sensor->enabled) { return; }
	// With no cogent listening the oldest are dropped: these are news, not state.
	while (sensor->events.size() >= 200) { sensor->events.removeFirst(); }
	sensor->events.append(event);
}

bool AideSurface::configureSensor(const QString& name, bool enabled, int minIntervalMs)
{
	const auto sensor = m_sensors.find(name);
	if (sensor == m_sensors.end()) { return false; }
	sensor->enabled = enabled;
	if (minIntervalMs >= 0) { sensor->minIntervalMs = qMax(100, minIntervalMs); }
	if (enabled && sensor->read) { sensor->dirty = true; }
	if (!enabled) { sensor->events = {}; }
	return true;
}

bool AideSurface::sensorEnabled(const QString& name) const
{
	const auto sensor = m_sensors.constFind(name);
	return sensor != m_sensors.constEnd() && sensor->enabled;
}

QJsonObject AideSurface::affordances() const
{
	QJsonArray sensors, actuators;
	for (const QString& name : m_sensorOrder)
	{
		const SensorEntry& sensor = m_sensors[name];
		sensors.append(QJsonObject{{"name", name}, {"description", sensor.description},
			{"reports", sensor.read ? "state" : "events"}, {"enabled", sensor.enabled},
			{"min_interval_ms", sensor.minIntervalMs}});
	}
	for (const QString& name : m_actuatorOrder)
	{
		const ActuatorEntry& actuator = m_actuators[name];
		actuators.append(QJsonObject{{"name", name}, {"description", actuator.description},
			{"params", actuator.params}});
	}
	return {{"kind", "affordances"}, {"app", "lmms"}, {"sensors", sensors}, {"actuators", actuators}};
}

QJsonValue AideSurface::readSensor(const QString& name, int detail) const
{
	const auto sensor = m_sensors.constFind(name);
	return sensor != m_sensors.constEnd() && sensor->read ? sensor->read(detail) : QJsonValue();
}

QJsonArray AideSurface::pendingEvents(const QString& name) const
{
	const auto sensor = m_sensors.constFind(name);
	return sensor != m_sensors.constEnd() ? sensor->events : QJsonArray();
}

AideOutcome AideSurface::actuate(const QString& name, const QJsonObject& args)
{
	const auto actuator = m_actuators.constFind(name);
	if (actuator == m_actuators.constEnd())
	{
		return AideOutcome::failed(QString("LMMS has no actuator named %1. The `affordances` event lists them.").arg(name));
	}
	// Nothing a cogent asks for may take LMMS down: what an actuator throws is
	// its failure, told to the cogent.
	++m_acting;
	AideOutcome outcome;
	try
	{
		outcome = actuator->act(args);
	}
	catch (const std::exception& error)
	{
		outcome = AideOutcome::failed(QString("LMMS could not do that: %1").arg(QString::fromLocal8Bit(error.what())));
	}
	--m_acting;
	return outcome;
}

QJsonObject AideSurface::act(const QJsonObject& data, QString* rejected)
{
	const auto reject = [rejected](const QString& why) {
		if (rejected) { *rejected = why; }
		return QJsonObject();
	};
	if (data.contains("kind") && data.value("kind").toString() != "actuate")
	{
		return reject("LMMS takes actions of kind `actuate`.");
	}
	const auto one = [this](const QJsonObject& action) {
		const QString name = action.value("actuator").toString();
		const AideOutcome outcome = actuate(name, action.value("args").toObject());
		QJsonObject answer{{"ok", outcome.ok}};
		if (outcome.ok) { answer.insert("result", outcome.value); }
		else { answer.insert("error", outcome.error); }
		return answer;
	};
	QJsonObject answer;
	if (data.value("actions").isArray())
	{
		QJsonArray results;
		bool ok = true;
		for (const QJsonValue action : data.value("actions").toArray())
		{
			QJsonObject result = one(action.toObject());
			result.insert("actuator", action.toObject().value("actuator"));
			ok = result.value("ok").toBool();
			results.append(result);
			if (!ok) { break; }
		}
		answer = {{"ok", ok}, {"results", results}};
	}
	else if (data.value("actuator").isString())
	{
		answer = one(data);
	}
	else
	{
		return reject("An action names its `actuator`, or lists `actions`.");
	}
	emit acted(data, answer);
	return answer;
}

void AideSurface::onBound()
{
	m_offered = false;
	m_offering = false;
	m_holdUntil = 0;
	for (SensorEntry& sensor : m_sensors)
	{
		sensor.inFlight = false;
		sensor.detail = 0;
		if (sensor.read) { sensor.dirty = true; }
	}
	m_link->registerClientGuide(Guide);
	openSessions();
}

void AideSurface::onLost()
{
	if (m_busy > 0)
	{
		m_busy = 0;
		emit chatBusy(false);
	}
}

// The chat the user writes in, and the session the sensors and actuators
// belong to. Both are opened again with the ids that opened them before.
void AideSurface::openSessions()
{
	const AideScope scope{m_coworld, m_league};
	m_link->sessionOpen(openIdOf("chat", m_coworld), scope, "lmms", "native", "user",
		[this](const QJsonValue& result, const AideError* error) {
			if (error)
			{
				emit chatMessage("assistant", "LMMS", tr("The chat could not be opened: %1").arg(error->message));
				return;
			}
			m_chatSession = result.toObject().value("session").toObject().value("id").toString();
			readHistory();
		});
	m_link->sessionOpen(openIdOf("surface", m_coworld), scope, "lmms", "native", "surface",
		[this](const QJsonValue& result, const AideError* error) {
			if (!error) { m_surfaceSession = result.toObject().value("session").toObject().value("id").toString(); }
		});
}

void AideSurface::readHistory()
{
	m_link->chatHistory(m_chatSession, 50, -1, [this](const QJsonValue& result, const AideError* error) {
		if (error) { return; }
		emit chatCleared();
		// The newest page comes newest first.
		const QJsonArray items = result.toObject().value("items").toArray();
		for (auto item = items.size() - 1; item >= 0; --item)
		{
			const QJsonObject record = items.at(item).toObject();
			const QJsonObject message = record.value("message").toObject();
			const QString role = message.value("role").toString();
			const QString text = textOf(message.value("content"));
			if (record.value("kind").toString("message") != "message" || text.isEmpty()) { continue; }
			if (role == "user" || role == "assistant") { emit chatMessage(role, message.value("name").toString(), text); }
		}
	});
}

void AideSurface::onNotified(const QString& name, const QJsonObject& params)
{
	if (name == "aide.presence")
	{
		if (params.value("present").toBool())
		{
			// A backend that has just come holds neither the guide nor the lists.
			m_link->registerClientGuide(Guide);
			m_offered = false;
			m_offering = false;
			m_holdUntil = 0;
			for (SensorEntry& sensor : m_sensors)
			{
				if (sensor.read) { sensor.dirty = true; }
			}
		}
		return;
	}
	const QString session = params.value("session_id").toString();
	if (session.isEmpty() || (session != m_chatSession && session != m_surfaceSession)) { return; }
	if (name == "chat.message")
	{
		const QJsonObject message = params.value("message").toObject();
		const QString text = textOf(message.value("content"));
		// The user's own message is shown when it is sent.
		if (message.value("role").toString() == "assistant" && !text.isEmpty()
			&& params.value("kind").toString("message") != "continuation")
		{
			emit chatMessage("assistant", message.value("name").toString(), text);
		}
	}
	else if (name == "chat.finished" && session == m_chatSession && m_busy > 0)
	{
		if (--m_busy == 0) { emit chatBusy(false); }
	}
}

void AideSurface::onRequested(const QString& id, const QString& name, const QJsonObject& params)
{
	if (name == "surface.act")
	{
		QString rejected;
		const QJsonObject answer = act(params.value("data").toObject(), &rejected);
		if (rejected.isEmpty()) { m_link->reply(id, {{"data", answer}}); }
		else { m_link->reject(id, rejected); }
	}
	else if (name == "clarification.request")
	{
		// Shown in the chat; what the user writes next is the answer.
		m_question = id;
		m_questionScope = params.value("scope").toObject();
		emit chatMessage("assistant", {}, params.value("prompt").toString());
		m_link->reply(id, {{"accepted", true}});
	}
	else
	{
		m_link->refuse(id, "unsupported", QString("LMMS doesn't support %1.").arg(name));
	}
}

void AideSurface::sendChat(const QString& text)
{
	if (text.trimmed().isEmpty()) { return; }
	emit chatMessage("user", {}, text);
	if (!connected() || m_chatSession.isEmpty())
	{
		emit chatMessage("assistant", "LMMS", tr("Not sent: %1").arg(m_status));
		return;
	}
	if (!m_question.isEmpty())
	{
		m_link->clarificationResponse(m_question, text, m_questionScope);
		m_question.clear();
		return;
	}
	if (++m_busy == 1) { emit chatBusy(true); }
	m_link->chatSend(m_chatSession, text, {{"app", "lmms"}}, [this](const QJsonValue&, const AideError* error) {
		if (!error) { return; }
		if (m_busy > 0 && --m_busy == 0) { emit chatBusy(false); }
		emit chatMessage("assistant", "LMMS", tr("Not sent: %1").arg(error->message));
	});
}

void AideSurface::pushAffordances()
{
	m_offering = true;
	m_link->call("surface.event", {{"scope", scope()}, {"data", affordances()}},
		[this](const QJsonValue&, const AideError* error) {
			m_offering = false;
			if (error) { pushRefused({}, *error); }
			else
			{
				m_offered = true;
				setStatus(m_link->status());
			}
		});
}

// Sends what is due. Each sensor has at most one push under way, and a
// value that changes while one is under way is read again afterwards, so a
// burst of changes costs the cogent one event.
void AideSurface::pump()
{
	if (!connected() || m_surfaceSession.isEmpty() || now() < m_holdUntil) { return; }
	if (!m_offered)
	{
		if (!m_offering) { pushAffordances(); }
		return;
	}
	for (const QString& name : m_sensorOrder)
	{
		SensorEntry& sensor = m_sensors[name];
		const bool due = sensor.read ? sensor.dirty : !sensor.events.isEmpty();
		if (sensor.enabled && due && !sensor.inFlight && now() - sensor.pushedAt >= sensor.minIntervalMs)
		{
			push(sensor);
		}
	}
}

void AideSurface::push(SensorEntry& sensor)
{
	QJsonValue value;
	if (sensor.read)
	{
		value = sensor.read(sensor.detail);
		sensor.dirty = false;
	}
	else
	{
		value = QJsonObject{{"events", sensor.events}};
		sensor.events = {};
	}
	sensor.inFlight = true;
	sensor.pushedAt = now();
	const QString name = sensor.name;
	m_link->call("surface.event", {{"scope", scope()}, {"data", QJsonObject{
		{"kind", "sensor"}, {"sensor", name}, {"seq", ++sensor.seq}, {"value", value}}}},
		[this, name](const QJsonValue&, const AideError* error) {
			const auto sensor = m_sensors.find(name);
			if (sensor == m_sensors.end()) { return; }
			sensor->inFlight = false;
			if (error) { pushRefused(name, *error); }
		});
}

void AideSurface::pushRefused(const QString& name, const AideError& error)
{
	const auto sensor = m_sensors.find(name);
	const bool state = sensor != m_sensors.end() && sensor->read;
	if (error.kind == "too_large")
	{
		// The sensor leaves more out next time, and says so in its value.
		if (state && sensor->detail < 3)
		{
			++sensor->detail;
			sensor->dirty = true;
		}
		return;
	}
	if (state) { sensor->dirty = true; }
	if (error.kind == "closed" || error.kind == "timeout") { return; }
	if (error.kind == "unsupported" || error.kind == "not_found")
	{
		// The cogent has no policy that takes this program's events. The chat
		// works without one; the events are offered again later.
		m_holdUntil = now() + 30'000;
		setStatus(tr("Connected. Your cogent has no policy for LMMS yet, so it cannot see or change the project."));
		return;
	}
	m_holdUntil = now() + qMax(2'000, error.retryAfterMs);
}

} // namespace lmms
