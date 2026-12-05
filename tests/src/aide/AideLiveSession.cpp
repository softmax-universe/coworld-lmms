/*
 * AideLiveSession.cpp - LMMS without its window, connected to a real cogent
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

// The engine, a new project and the AIDE surface, with a script in the
// user's place. It reads one JSON object per line on standard input:
//
//   {"chat": "text"}                     what the user types in the chat
//   {"set": {"id": 12, "value": 60}}     the user turns a control
//   {"project": true}                    print the whole project, as a pull of it answers
//   {"quit": true}
//
// and prints one JSON object per line: `connection` (the link, with `status`
// in words), `chat` (each message as it joins the thread), `chat_state`,
// `acted` (each action of the cogent's, with LMMS's answer), `pulled` (each
// pull of the cogent's, with LMMS's answer, and the size of audio in place of
// the audio), `error` and `project`.
//
//   AideLiveSession CONFIG_FILE
//
// CONFIG_FILE is an LMMS configuration of its own, so the user's is not
// read or written. Where it connects is the AIDE SDK's to say, from the
// environment: the cogent of the account `softmax login` saved (or of
// SOFTMAX_TOKEN), or, with AIDE_RELAY_URL and AIDE_WORKSPACE_ID, a relay
// that stands in for Softmax's.

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSocketNotifier>
#include <cstdio>

#include "AideDescribe.h"
#include "AideSurface.h"
#include "AutomatableModel.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "NotePlayHandle.h"
#include "ProjectJournal.h"
#include "Song.h"

using namespace lmms;

namespace {

void say(const QJsonObject& line)
{
	std::puts(QJsonDocument(line).toJson(QJsonDocument::Compact).constData());
	std::fflush(stdout);
}

QJsonObject shown(const softmax::aide::AideError& error)
{
	QJsonObject line{{"kind", error.kind}, {"message", error.message}};
	if (!error.data.isEmpty()) { line.insert("data", error.data); }
	return line;
}

// LMMS's answer to an action or a pull, with the size of audio in place of the audio.
QJsonObject shown(const AideResult& result)
{
	if (!result.ok()) { return {{"error", shown(*result.error)}}; }
	QJsonObject value = result.value.toObject();
	if (value.contains("base64"))
	{
		value.insert("base64", QString("(%1 characters)").arg(value.value("base64").toString().size()));
	}
	return {{"value", result.value.isObject() ? QJsonValue(value) : result.value}};
}

// What the user does to a control: a checkpoint, then the new value, as a
// knob's widget does it.
QJsonObject userSets(const QJsonObject& args)
{
	auto control = dynamic_cast<AutomatableModel*>(aide::objectOf(args.value("id")));
	if (!control) { return {{"ok", false}, {"error", "No control has that id."}}; }
	control->addJournalCheckPoint();
	control->setValue(static_cast<float>(args.value("value").toDouble()));
	return {{"ok", true}, {"value", control->value<float>()}};
}

} // namespace

int main(int argc, char** argv)
{
	QCoreApplication application(argc, argv);
	if (argc != 2)
	{
		std::fputs("usage: AideLiveSession CONFIG_FILE\n", stderr);
		return 2;
	}
	ConfigManager::inst()->loadConfigFile(QString::fromLocal8Bit(argv[1]));
	// As main() does: the cogent may pull a render, which plays notes.
	NotePlayHandleManager::init();
	Engine::init(false);
	Engine::getSong()->createNewProject();
	Engine::projectJournal()->setJournalling(true);

	AideSurface surface;
	registerAideSensors(surface);
	registerAideActuators(surface);
	using namespace softmax::aide;
	Aide* aide = surface.aide();
	QObject::connect(aide, &Aide::connectionChanged, [](const AideConnection& connection) {
		QJsonObject line{{"status", connection.status}, {"present", connection.present}, {"ready", connection.ready}};
		if (!connection.workspace.isEmpty()) { line.insert("workspace", connection.workspace); }
		if (connection.error) { line.insert("error", shown(*connection.error)); }
		say({{"connection", line}});
	});
	QObject::connect(aide, &Aide::errorOccurred, [](const AideError& error) { say({{"error", shown(error)}}); });
	QObject::connect(aide->chat(), &AideChat::messageAdded, [](const AideMessage& message) { say({{"chat", message.json}}); });
	QObject::connect(aide->chat(), &AideChat::stateChanged, [](const AideChatState& state) {
		QJsonObject line{{"busy", state.busy}};
		if (!state.activity.isEmpty()) { line.insert("activity", state.activity); }
		if (state.error) { line.insert("error", shown(*state.error)); }
		say({{"chat_state", line}});
	});
	// A message the cogent did not take: why, so that the script need not wait for an answer to it.
	QObject::connect(aide->chat(), &AideChat::changed, [aide] {
		for (const AidePendingMessage& pending : aide->chat()->pending())
		{
			if (!pending.error) { continue; }
			say({{"not_sent", QJsonObject{{"text", pending.text}, {"error", shown(*pending.error)}}}});
			aide->chat()->discard(pending.id);
			return;
		}
	});
	QObject::connect(&surface, &AideSurface::acted, [](const QString& actuator, const QJsonObject& args, const AideResult& result) {
		say({{"acted", QJsonObject{{"actuator", actuator}, {"args", args}, {"answer", shown(result)}}}});
	});
	QObject::connect(&surface, &AideSurface::pulled, [](const QString& sensor, const QJsonObject& args, const AideResult& result) {
		say({{"pulled", QJsonObject{{"sensor", sensor}, {"args", args}, {"answer", shown(result)}}}});
	});

	QFile input;
	if (!input.open(stdin, QIODevice::ReadOnly)) { return 2; }
	QSocketNotifier readable(fileno(stdin), QSocketNotifier::Read);
	QObject::connect(&readable, &QSocketNotifier::activated, [&] {
		const QByteArray line = input.readLine();
		if (line.isEmpty())
		{
			// The script closed its end: the session is over.
			readable.setEnabled(false);
			application.quit();
			return;
		}
		const QJsonObject command = QJsonDocument::fromJson(line).object();
		if (command.contains("chat")) { aide->chat()->send(command.value("chat").toString()); }
		else if (command.contains("set")) { say({{"set", userSets(command.value("set").toObject())}}); }
		else if (command.contains("project")) { say({{"project", aide::describeProject(AideDetail::Everything)}}); }
		else if (command.contains("quit")) { application.quit(); }
		else { say({{"error", QJsonObject{{"kind", "invalid"}, {"message", "Not a command: " + QString::fromUtf8(line.trimmed())}}}}); }
	});

	surface.start();
	say({{"ready", true}});
	const int result = application.exec();
	Engine::destroy();
	NotePlayHandleManager::free();
	return result;
}
