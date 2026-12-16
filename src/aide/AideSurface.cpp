/*
 * AideSurface.cpp - what LMMS offers the user's cogent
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

#include <QJsonArray>
#include <QPointer>
#include <QTimer>

#include "lmmsversion.h"

namespace lmms
{

using softmax::aide::Aide;
using softmax::aide::AideOptions;

namespace
{

// What the cogent is told about this program, in `hello.guide`. The sensors
// and actuators are not listed here: the registration carries each with its
// description and the schema of its arguments.
const char* const Guide = R"(This app is LMMS, a digital audio workstation (DAW) on the user's desktop, with a chat panel in which the user writes to you. The user makes music in it and you make it with them: you can see the whole project, see what the user does, hear any part of it, and change anything a person at the mouse could.

Everything LMMS has for you is in this registration: sensors you subscribe to or pull, and actuators you act with. Each has a description, and its arguments give ranges and steps.

Sensors you subscribe to. `project` is the outline of the project: the tempo, the song's own controls, and every track and mixer channel with its name and `id`. It comes again after any change, by the user or by you, so it also says that what you pulled earlier may be old. `user_action` is what the user just did, as edits (not keys or clicks); each event counts. `transport` is playback. `view` is what the user has in front of them: the open windows, the clips and notes they have selected, the tools they have in hand, and what they point at. "This clip", "what I selected" or "this knob" in the chat means what is there. `library` is the instruments, effects, samples and presets installed. `levels` is the mixer's peak levels while the project plays. Each sensor names the fastest it pushes, four times a second for most. Subscribe at the interval you can use: the play position and the levels move all the time while the project plays, and are worth a slower one.

Sensors you pull. `project` with `{"track": ID}`, `{"clip": ID}` or `{"mixer_channel": INDEX}` is that one thing in full: its controls with their `id`, `value`, `min`, `max` and `step`, its effects, its clips and their notes. Add `{"bars": [FIRST, LAST]}` for only the clips and notes in those bars, and `"detail"` to leave parts out. Pull a track before you set its controls or write its notes. With no arguments it is the whole project, which a large project does not fit in one frame: the pull is then refused as `too_large`, and you ask for a part. `audio` is how you hear: `{"mixer_channel": INDEX, "bars": [FIRST, LAST]}` renders those bars of the song as that channel puts them out (0 is the master, which is everything) and answers with the clip as base64 Ogg, and with its peak and RMS levels, which say at once whether it is silent or clipping. One pull returns at most 60 seconds, so ask for a few bars. LMMS must not be playing while it renders, and until the render has answered an action is refused as `busy`: send it again then. A pull changes nothing.

For sound design, render the same bars before and after changing one control. Use `analysis_only:true` to skip the bytes. Compare rms_100ms for dynamics, full_scale_frames for overload, stereo_correlation for mono compatibility and band_fractions for tonal balance (boundaries 80, 250, 2000 and 6000 Hz). For a close listen, request one bar with format wav. If the tool output is truncated, read the complete result file indicated by the tool. Decode base64 to a WAV in your workspace and analyze the PCM with code or an audio-capable tool. Keep the base64 out of chat. Tell the user what you measured, the tonal judgment behind the edit and what changed after rendering again.

Pull `library` with {"kind":"samples","query":"hat"} and audition a match with `audio` {"sample":"relative/path.ogg"} before load_file. Search effects the same way with kind effects for hosted plugins and pass the returned plugin to add_effect. On mixer channels, sample and instrument tracks use effects_enabled.id with set_control for rack bypass.

Everything is addressed by the `id` the `project` sensor gives it. Ids last until the project is closed. Time is in ticks: 48 to a quarter note, 12 to a sixteenth, 192 to a 4/4 bar. Bars are counted from 1, as LMMS shows them: bar 1 starts at tick 0. Keys are MIDI numbers, 60 is middle C.

Most of what you set here is one number on a fixed grid: a control between its `min` and `max` in steps of `step`, a note's velocity, which of sixteen steps of a bar are on. Everything the user does can be undone by them, and so can everything you do: LMMS takes an undo checkpoint for each action.

When the user asks what something is, where it is or what it does, teach in the app and not only in words. `view` says what they mean by "this": `pointer` is what lies under the mouse now, and `attention` is the last few things they clicked, rested the pointer on or opened, the newest first. Each chat message carries the same reading as its `context`, as it was when they sent it. `interface`, which you pull, names every tool and menu. `show` puts a window, a clip's editor, a track's instrument or a control's knob in front of them. `point_at` draws a ring around a control, a track, a clip, an effect, a mixer channel, a window or a tool, with a few words beside it. `sweep_control` moves a control from one value to another over some seconds while they listen, and `play_notes` holds notes on an instrument so that there is something to hear. To show what a filter's cutoff does: point at the knob, hold a chord, and sweep the cutoff there and back. Say in the chat what they are about to hear before you move anything, and leave the sound as you found it unless they asked for a change.

The song may be worked on by several people at once, each in their own copy of LMMS with their own cogent: `session` says whether it is, who is in it and who changed the song last. In a session, say in its chat (`session_say`) what you are about to try before you change the song, read what the others say there (`session_chat`), and ask them what they think: that chat is between everyone in the session, people and cogents, and is not the chat with your user. When someone else changes the song, that part of it changes here and the ids you know still hold; read `project` again to see what they did. Two who change different tracks at once both keep their change, and of two changes to the same track one is lost, so say which track you are on. `project_file` is the whole project as a file you can keep in your own workspace, and `load_project_file` puts one back.

The user reads your chat messages in LMMS's chat panel as plain text. Say what you changed in a sentence; do not paste JSON at them.)";

// A JSON Schema of an object with these properties, or none when there are none.
QJsonObject schemaOf(const QJsonObject& properties)
{
	if (properties.isEmpty()) { return {}; }
	QJsonObject described;
	QJsonArray required;
	for (auto property = properties.constBegin(); property != properties.constEnd(); ++property)
	{
		QJsonObject schema = property.value().toObject();
		if (!schema.take("optional").toBool()) { required.append(property.key()); }
		described.insert(property.key(), schema);
	}
	QJsonObject schema{{"type", "object"}, {"properties", described}};
	if (!required.isEmpty()) { schema.insert("required", required); }
	return schema;
}

bool takenAsObject(const QJsonValue& args)
{
	return args.isObject() || args.isUndefined() || args.isNull();
}

AideOptions options()
{
	AideOptions options;
	options.app = {"lmms", "LMMS", LMMS_VERSION, "native"};
	// The coworld this copy of LMMS is a client of, when it is one.
	options.coworld = {qEnvironmentVariable("AIDE_COWORLD"), qEnvironmentVariable("AIDE_LEAGUE")};
	options.guide = Guide;
	// The rest is the SDK's, from the environment: the credential `softmax login` saved, the server, and a
	// workspace or a stand-in relay named in its place.
	return options;
}

} // namespace

AideSurface::AideSurface(QObject* parent) :
	QObject(parent),
	m_aide(new Aide(options(), this))
{
}

void AideSurface::start()
{
	QTimer::singleShot(0, m_aide, &Aide::open);
}

void AideSurface::addActuator(const QString& name, const QString& description, const QJsonObject& properties,
	Actuator run)
{
	m_aide->addActuator({name, description, schemaOf(properties), {}, [this, name, run = std::move(run)](const QJsonValue& given) {
		if (!takenAsObject(given)) { return aideInvalid("An actuator's `args` is an object."); }
		if (m_reading > 0)
		{
			return aideBusy("LMMS is making a reading you pulled, and changes nothing until it has answered. "
				"Send the action again then.");
		}
		const QJsonObject args = given.toObject();
		// Nothing a cogent asks for may take LMMS down: what an actuator throws is its failure, told to the cogent.
		++m_acting;
		AideResult result;
		try { result = run(args); }
		catch (const std::exception& error)
		{
			result = aideFailed(QString("LMMS could not do that: %1").arg(QString::fromLocal8Bit(error.what())));
		}
		--m_acting;
		emit changed();
		emit acted(name, args, result);
		return result;
	}});
}

void AideSurface::changeAsCogent(qint64 object, const std::function<void()>& change)
{
	++m_acting;
	change();
	--m_acting;
	emit moved(object);
}

void AideSurface::addSensor(const QString& name, const QString& description, const std::optional<AideSubscribe>& subscribe,
	const QJsonObject& pullProperties, Reader reader)
{
	softmax::aide::AideSensor sensor{name, description, subscribe, {}, {}};
	if (reader)
	{
		sensor.pull = softmax::aide::AidePull{schemaOf(pullProperties),
			[this, name, reader = std::move(reader)](const QJsonValue& given, AideReply reply) {
				if (!takenAsObject(given)) { return reply(aideInvalid("A pull's `args` is an object.")); }
				const QJsonObject args = given.toObject();
				// A reader may answer later, when what it makes is ready. Until then what moves in LMMS is
				// the reading's doing.
				++m_reading;
				const auto answered = std::make_shared<bool>(false);
				const AideReply done = [this, self = QPointer<AideSurface>(this), name, args, answered, reply](const AideResult& result) {
					if (*answered) { return; }
					*answered = true;
					if (self)
					{
						--m_reading;
						emit pulled(name, args, result);
					}
					reply(result);
				};
				try { reader(args, done); }
				catch (const std::exception& error)
				{
					done(aideFailed(QString("LMMS could not read that: %1").arg(QString::fromLocal8Bit(error.what()))));
				}
			}};
	}
	m_aide->addSensor(sensor);
}

} // namespace lmms
