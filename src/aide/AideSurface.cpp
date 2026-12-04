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
#include <memory>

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

LMMS is a surface. It opens a `surface` session and pushes `surface.event`s; it takes `surface.act` and `surface.pull`. A policy with `on: "surface.event"` receives the events, a policy acts with `aide act`, and a policy asks LMMS for a reading with `aide pull`. A pull reads and changes nothing; an action changes something. Never send one as the other.

LMMS pushes a sensor as often as it changes, several times a second while the user works. Take the events with one policy that stays running and reads each as a line (a daemon with `on: "surface.event"`, where your harness has it), not with a program started for each event, and drop there what you have no use for. Let that program keep the newest value of each sensor and decide what is worth a model's time. The `configure_sensor` actuator slows a sensor or turns it off at the source.

Events, in `data`:
- `{"kind": "affordances", "sensors": [...], "actuators": [...]}`: everything LMMS reports and everything you can do in it, sent once per connection. Each actuator has `name`, `description` and `params` (JSON Schema properties). Each sensor has `name`, `description`, `reports` (`state` or `events` for one that is pushed, `request` for one you only pull) and, when a pull of it takes arguments, `args`. Keep it: it is the reference for every action and every pull.
- `{"kind": "sensor", "sensor": NAME, "seq": N, "reports": "state" or "events", "value": ...}`: one sensor's value. Of a sensor that reports a `state`, only the newest value matters. One that reports `events` sends `{"events": [...]}`, a batch of things that happened: every batch counts, none replaces another. `project` is the outline of the project: the tempo, the song's own controls, and every track and mixer channel with its name and `id`. It comes again after any change, by the user or by you, so it also says that what you pulled earlier may be old. `user_action` is what the user just did, as edits (not keys or clicks). `transport` is playback. `view` is what the user has in front of them: the open windows, and the clips and notes they have selected. `library` is the instruments, effects, samples and presets installed. `levels` is the mixer's peak levels, off until you turn it on with the `configure_sensor` actuator.

Pulls, as the JSON given to `aide pull`:
- `{"sensor": NAME, "args": {...}}`, answered `{"ok": true, "sensor": NAME, "value": ...}` or `{"ok": false, "error": "..."}`.
- `project` with `{"track": ID}`, `{"clip": ID}` or `{"mixer_channel": INDEX}` is that one thing in full: its controls with their `id`, `value`, `min`, `max` and `step`, its effects, its clips and their notes. Add `{"bars": [FIRST, LAST]}` for only the clips and notes in those bars, and `"detail"` to leave parts out. Pull a track before you set its controls or write its notes. With no arguments it is the whole project, which a large project does not fit in one message: the pull then fails with `too_large`, and you ask for a part.
- `audio` is how you hear. `{"mixer_channel": INDEX, "bars": [FIRST, LAST]}` renders those bars of the song as that channel puts them out (0 is the master, which is everything) and answers with the clip as base64 Ogg, and with its peak and RMS levels, which say at once whether it is silent or clipping. One pull returns at most 60 seconds, so ask for a few bars. LMMS must not be playing while it renders, and it takes no action until the render has answered.

Actions, as the JSON given to `aide act`:
- `{"kind": "actuate", "actuator": NAME, "args": {...}}`, answered `{"ok": true, "result": ...}` or `{"ok": false, "error": "..."}`.
- `{"kind": "actuate", "actions": [{"actuator": NAME, "args": {...}}, ...]}` applies several in order and stops at the first that fails.

Everything is addressed by the `id` the `project` sensor gives it. Ids last until the project is closed. Time is in ticks: 48 to a quarter note, 12 to a sixteenth, 192 to a 4/4 bar. Bars are counted from 1, as LMMS shows them: bar 1 starts at tick 0. Keys are MIDI numbers, 60 is middle C.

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

// How much of a chat is read back: the newest of a longer one.
const qsizetype MostHistory = 1000;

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
		// Kept now: LMMS writes its settings when it quits, and one that crashes would open another chat next time.
		ConfigManager::inst()->saveConfigFile();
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

void AideSurface::registerReader(const QString& name, const QJsonObject& params, Reader reader)
{
	const auto sensor = m_sensors.find(name);
	if (sensor == m_sensors.end()) { return; }
	sensor->params = params;
	sensor->reader = std::move(reader);
	m_offered = false;
}

void AideSurface::registerPulledSensor(const QString& name, const QString& description, const QJsonObject& params,
	Reader reader)
{
	registerSensor(name, description, 0, nullptr);
	SensorEntry& sensor = m_sensors[name];
	sensor.dirty = false;
	sensor.pushed = false;
	registerReader(name, params, std::move(reader));
}

void AideSurface::sensorChanged(const QString& name)
{
	const auto sensor = m_sensors.find(name);
	if (sensor == m_sensors.end() || !sensor->read) { return; }
	sensor->dirty = true;
	emit sensorDue(name);
}

void AideSurface::sensorEvent(const QString& name, const QJsonObject& event)
{
	const auto sensor = m_sensors.find(name);
	if (sensor == m_sensors.end() || sensor->read || !sensor->pushed || !sensor->enabled) { return; }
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
		QJsonObject offered{{"name", name}, {"description", sensor.description},
			{"reports", !sensor.pushed ? "request" : sensor.read ? "state" : "events"}};
		if (sensor.pushed)
		{
			offered.insert("enabled", sensor.enabled);
			offered.insert("min_interval_ms", sensor.minIntervalMs);
		}
		// What a `surface.pull` of it takes. A sensor that reports events has nothing to pull.
		if (sensor.read || sensor.reader) { offered.insert("pull", true); }
		if (sensor.reader) { offered.insert("args", sensor.params); }
		sensors.append(offered);
	}
	for (const QString& name : m_actuatorOrder)
	{
		const ActuatorEntry& actuator = m_actuators[name];
		actuators.append(QJsonObject{{"name", name}, {"description", actuator.description},
			{"params", actuator.params}});
	}
	return {{"kind", "affordances"}, {"app", "lmms"}, {"sensors", sensors}, {"actuators", actuators}};
}

QJsonValue AideSurface::readSensor(const QString& name) const
{
	const auto sensor = m_sensors.constFind(name);
	return sensor != m_sensors.constEnd() && sensor->read ? sensor->read() : QJsonValue();
}

QString AideSurface::pull(const QJsonObject& data, std::function<void(const QJsonObject& answer)> answered)
{
	if (!data.value("sensor").isString()) { return "A pull names its `sensor`, and may give `args`."; }
	if (data.contains("args") && !data.value("args").isObject()) { return "A pull's `args` is an object."; }
	const QString name = data.value("sensor").toString();
	const auto finish = [answered = std::move(answered), name](const AideOutcome& reading) {
		QJsonObject answer{{"ok", reading.ok}, {"sensor", name}};
		if (reading.ok) { answer.insert("value", reading.value); }
		else { answer.insert("error", reading.error); }
		answered(answer);
	};
	const auto sensor = m_sensors.constFind(name);
	if (sensor == m_sensors.constEnd())
	{
		finish(AideOutcome::failed(QString("LMMS has no sensor named %1. The `affordances` event lists them.").arg(name)));
		return {};
	}
	if (!sensor->reader)
	{
		if (sensor->read) { finish(AideOutcome::done(sensor->read())); }
		else { finish(AideOutcome::failed(QString("`%1` reports events as they happen. There is nothing to pull.").arg(name))); }
		return {};
	}
	// A reader may answer later, when what it makes is ready. Until then what
	// moves in LMMS is the reading's doing, and no reader may take LMMS down.
	++m_reading;
	const auto answeredAlready = std::make_shared<bool>(false);
	const Answer answer = [this, answeredAlready, finish](const AideOutcome& reading) {
		if (*answeredAlready) { return; }
		*answeredAlready = true;
		--m_reading;
		finish(reading);
	};
	try
	{
		sensor->reader(data.value("args").toObject(), answer);
	}
	catch (const std::exception& error)
	{
		answer(AideOutcome::failed(QString("LMMS could not read that: %1").arg(QString::fromLocal8Bit(error.what()))));
	}
	return {};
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
	if (m_reading > 0)
	{
		// A reading that takes time is a render, which plays the song where nobody hears it.
		return AideOutcome::failed("LMMS is making a reading you pulled, and changes nothing until it has answered. "
			"Send the action again then.");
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
	else if (data.contains("sensor"))
	{
		return reject("A sensor is read with `surface.pull` (`aide pull`), never as an action.");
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
	++m_connection;
	m_offered = false;
	m_offering = false;
	m_holdUntil = 0;
	for (SensorEntry& sensor : m_sensors)
	{
		sensor.inFlight = false;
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

void AideSurface::readHistory(const QString& before)
{
	if (before.isEmpty()) { m_history.clear(); }
	QJsonObject params{{"session_id", m_chatSession}, {"limit", 100}};
	if (!before.isEmpty()) { params.insert("cursor", before); }
	const quint64 connection = m_connection;
	m_link->call("chat.history", params, [this, connection](const QJsonValue& result, const AideError* error) {
		// A page that a connection before this one asked for belongs to a reading that was given up.
		if (connection != m_connection) { return; }
		// Without the newest page the chat stays as it is. Without an older one, what was read is shown.
		if (error && m_history.isEmpty()) { return; }
		const QString older = takeHistory(error ? QJsonObject() : result.toObject());
		if (!older.isEmpty()) { readHistory(older); }
	});
}

QString AideSurface::takeHistory(const QJsonObject& page)
{
	const QJsonArray items = page.value("items").toArray();
	if (!items.isEmpty()) { m_history.prepend(items); }
	qsizetype read = 0;
	for (const QJsonArray& each : m_history) { read += each.size(); }
	const QString older = page.value("next_cursor").toString();
	if (!older.isEmpty() && !items.isEmpty() && read < MostHistory) { return older; }

	emit chatCleared();
	for (const QJsonArray& each : m_history)
	{
		for (const QJsonValue item : each)
		{
			const QJsonObject record = item.toObject();
			const QJsonObject message = record.value("message").toObject();
			const QString role = message.value("role").toString();
			const QString text = textOf(message.value("content"));
			// As when it arrived: a continuation is the harness's own, not said in the chat.
			if (record.value("kind").toString("message") == "continuation" || text.isEmpty()) { continue; }
			if (role == "user" || role == "assistant") { emit chatMessage(role, message.value("name").toString(), text); }
		}
	}
	m_history.clear();
	return {};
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
	else if (name == "surface.pull")
	{
		// The reading is the reply. One that was a while in the making is
		// answered only on the connection that asked: the cogent asks again
		// on a new one. An answer over the relay's limit is refused by the
		// link as `too_large`.
		const quint64 connection = m_connection;
		const QJsonObject query = params.value("data").toObject();
		const QString rejected = pull(query, [this, id, connection, query](const QJsonObject& answer) {
			if (m_link && connection == m_connection) { m_link->reply(id, {{"data", answer}}); }
			emit pulled(query, answer);
		});
		if (!rejected.isEmpty()) { m_link->reject(id, rejected); }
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
		if (sensor.pushed && sensor.enabled && due && !sensor.inFlight && now() - sensor.pushedAt >= sensor.minIntervalMs)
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
		value = sensor.read();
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
		{"kind", "sensor"}, {"sensor", name}, {"seq", ++sensor.seq},
		// As in the list of sensors: of a state only the newest matters, and of events every batch.
		{"reports", sensor.read ? "state" : "events"}, {"value", value}}}},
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
	// A value the relay has no room for is not sent again until it changes.
	// What a sensor pushes is small, and the cogent pulls the rest.
	if (error.kind == "too_large") { return; }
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
