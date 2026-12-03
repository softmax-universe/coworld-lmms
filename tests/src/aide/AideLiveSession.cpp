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
// and prints one JSON object per line: `status`, `chat`, `busy`, `acted`
// (each action of the cogent's, with LMMS's answer), `pulled` (each pull of
// the cogent's, with LMMS's answer, and the size of audio in place of the
// audio) and `project`.
//
//   AideLiveSession CONFIG_FILE
//
// CONFIG_FILE is an LMMS configuration of its own, so the user's is not
// read or written. The credential and the server are the surface's:
// SOFTMAX_TOKEN, or what `softmax login` saved.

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
	QObject::connect(&surface, &AideSurface::statusChanged, [](const QString& status) { say({{"status", status}}); });
	QObject::connect(&surface, &AideSurface::chatMessage, [](const QString& role, const QString& name, const QString& text) {
		say({{"chat", QJsonObject{{"role", role}, {"name", name}, {"text", text}}}});
	});
	QObject::connect(&surface, &AideSurface::chatCleared, [] { say({{"chat_cleared", true}}); });
	QObject::connect(&surface, &AideSurface::chatBusy, [](bool busy) { say({{"busy", busy}}); });
	QObject::connect(&surface, &AideSurface::acted, [](const QJsonObject& action, const QJsonObject& answer) {
		say({{"acted", QJsonObject{{"action", action}, {"answer", answer}}}});
	});
	QObject::connect(&surface, &AideSurface::pulled, [](const QJsonObject& query, const QJsonObject& answer) {
		QJsonObject shown = answer;
		QJsonObject value = shown.value("value").toObject();
		if (value.contains("base64"))
		{
			value.insert("base64", QString("(%1 characters)").arg(value.value("base64").toString().size()));
			shown.insert("value", value);
		}
		say({{"pulled", QJsonObject{{"query", query}, {"answer", shown}}}});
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
		if (command.contains("chat")) { surface.sendChat(command.value("chat").toString()); }
		else if (command.contains("set")) { say({{"set", userSets(command.value("set").toObject())}}); }
		else if (command.contains("project")) { say({{"project", aide::describeProject(AideDetail::Everything)}}); }
		else if (command.contains("quit")) { application.quit(); }
		else { say({{"error", "Not a command: " + QString::fromUtf8(line.trimmed())}}); }
	});

	surface.start();
	say({{"ready", true}});
	const int result = application.exec();
	Engine::destroy();
	NotePlayHandleManager::free();
	return result;
}
