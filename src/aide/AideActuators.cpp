/*
 * AideActuators.cpp - what LMMS lets the cogent do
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

#include <QFileInfo>

#include "AideDescribe.h"
#include "AideSurface.h"
#include "AudioBusHandle.h"
#include "AudioEngine.h"
#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "ComboBoxModel.h"
#include "ConfigManager.h"
#include "DataFile.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "MixerView.h"
#include "PatternStore.h"
#include "PluginFactory.h"
#include "ProjectJournal.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"
#include "TrackView.h"
#include "TrackContainerView.h"
#include "SongEditor.h"
#include "PatternEditor.h"

namespace lmms
{

namespace
{

using Args = const QJsonObject&;

// Each actuator's arguments, as JSON Schema properties.
QJsonObject id(const char* of) { return {{"type", "integer"}, {"description", of}}; }
QJsonObject text(const char* description) { return {{"type", "string"}, {"description", description}}; }
QJsonObject flag(const char* description) { return {{"type", "boolean"}, {"description", description}}; }
QJsonObject ticks(const char* description)
{
	return {{"type", "integer"}, {"minimum", 0}, {"description", QString(description) + " In ticks: 12 to a sixteenth, 192 to a 4/4 bar."}};
}
QJsonObject number(const char* description, double minimum, double maximum, double step)
{
	return {{"type", "number"}, {"minimum", minimum}, {"maximum", maximum}, {"multipleOf", step}, {"description", description}};
}
QJsonObject choice(const char* description, const QStringList& options)
{
	return {{"type", "string"}, {"enum", QJsonArray::fromStringList(options)}, {"description", description}};
}
QJsonObject optional(QJsonObject schema)
{
	schema.insert("optional", true);
	return schema;
}

// The object `key` names, or null with why in `error`.
template<class T> T* find(Args args, const char* key, const char* what, AideResult& error)
{
	auto* object = dynamic_cast<T*>(aide::objectOf(args.value(key)));
	if (!object) { error = aideInvalid(QString("`%1` must be the id of %2 in the project as the `project` sensor last reported it.").arg(key, what)); }
	return object;
}

// Held while the structure of the project changes under the audio threads.
struct ModelChange
{
	ModelChange() { Engine::audioEngine()->requestChangeInModel(); }
	~ModelChange() { Engine::audioEngine()->doneChangeInModel(); }
};

// A file as given, or under the samples or presets that came with LMMS.
// The file's real path, or nothing when there is no such file. LMMS names
// its own data with a Qt search path (`data:/samples/`), which Qt's file
// classes follow and the sample loader's do not.
QString resolved(const QString& file)
{
	QStringList candidates{file};
	if (QFileInfo(file).isRelative())
	{
		for (const QString& root : {ConfigManager::inst()->factorySamplesDir(), ConfigManager::inst()->factoryPresetsDir(),
			ConfigManager::inst()->userSamplesDir()})
		{
			candidates.append(root + file);
		}
	}
	for (const QString& candidate : candidates)
	{
		const QFileInfo info(candidate);
		if (info.isFile()) { return info.canonicalFilePath(); }
	}
	return {};
}

bool hasInstrument(const QString& plugin)
{
	for (const Plugin::Descriptor* each : getPluginFactory()->descriptors(Plugin::Type::Instrument))
	{
		if (plugin == each->name) { return true; }
	}
	return false;
}

AideResult setControl(AutomatableModel* control, const QJsonValue& given)
{
	float value = 0;
	if (given.isBool()) { value = given.toBool() ? 1 : 0; }
	else if (given.isString())
	{
		auto* list = dynamic_cast<ComboBoxModel*>(control);
		const int option = list ? list->findText(given.toString())
			: control->property("optionNames").toStringList().indexOf(given.toString());
		if (option < 0) { return aideInvalid(QString("The control %1 has no option named %2.").arg(control->fullDisplayName(), given.toString())); }
		value = option;
	}
	else if (given.isDouble()) { value = given.toDouble(); }
	else { return aideInvalid("`value` is a number, true or false, or the name of an option."); }
	const float minimum = control->minValue<float>(), maximum = control->maxValue<float>();
	if (value < minimum || value > maximum)
	{
		return aideInvalid(QString("The control %1 goes from %2 to %3.").arg(control->fullDisplayName()).arg(minimum).arg(maximum));
	}
	control->addJournalCheckPoint();
	control->setValue(aide::onGrid(control, value));
	return AideResult(aide::describeControl(control));
}

// The mixer channel, instrument track or sample track that owns the rack.
EffectChain* chainOf(Args args, AideResult& error)
{
	if (args.contains("mixer_channel") && args.contains("track"))
	{
		error = aideInvalid("Choose only one of mixer_channel and track.");
		return nullptr;
	}
	if (args.contains("mixer_channel"))
	{
		const int index = args.value("mixer_channel").toInt(-1);
		if (index < 0 || index >= Engine::mixer()->numChannels())
		{
			error = aideInvalid(QString("The mixer has channels 0 to %1.").arg(Engine::mixer()->numChannels() - 1));
			return nullptr;
		}
		return &Engine::mixer()->mixerChannel(index)->m_fxChain;
	}
	auto* track = aide::objectOf(args.value("track"));
	if (auto* instrument = dynamic_cast<InstrumentTrack*>(track)) { return instrument->audioBusHandle()->effects(); }
	if (auto* sample = dynamic_cast<SampleTrack*>(track)) { return sample->audioBusHandle()->effects(); }
	error = aideInvalid("Choose an instrument or sample track, or a mixer channel.");
	return nullptr;
}

// Removes a track as the window does: its row first, then the track. A row
// that outlives its track reads the track while it closes.
void removeTrack(Track* track)
{
	if (gui::getGUI())
	{
		gui::TrackContainerView* containers[] = {
			gui::getGUI()->songEditor() ? gui::getGUI()->songEditor()->m_editor : nullptr,
			gui::getGUI()->patternEditor() ? gui::getGUI()->patternEditor()->m_editor : nullptr};
		for (gui::TrackContainerView* container : containers)
		{
			if (!container) { continue; }
			for (gui::TrackView* view : container->trackViews())
			{
				if (view->getTrack() == track)
				{
					container->deleteTrackView(view);
					return;
				}
			}
		}
	}
	const ModelChange change;
	delete track;
}

void refreshMixerView()
{
	if (gui::getGUI() && gui::getGUI()->mixerView()) { gui::getGUI()->mixerView()->refreshDisplay(); }
}

AideResult setNotes(Args args)
{
	AideResult error;
	auto* clip = find<MidiClip>(args, "clip", "a MIDI clip", error);
	if (!clip) { return error; }
	const QJsonArray notes = args.value("notes").toArray();
	for (const QJsonValue each : notes)
	{
		const QJsonObject note = each.toObject();
		const int key = note.value("key").toInt(-1);
		if (key < 0 || key >= NumKeys || note.value("pos").toInt(-1) < 0 || note.value("len").toInt(12) == 0)
		{
			return aideInvalid("Each note needs `pos` of 0 or more, `key` from 0 to 127, and a `len` that is not 0.");
		}
	}
	clip->addJournalCheckPoint();
	if (args.value("replace").toBool(true)) { clip->clearNotes(); }
	for (const QJsonValue each : notes)
	{
		const QJsonObject note = each.toObject();
		clip->addNote(Note(TimePos(note.value("len").toInt(12)), TimePos(note.value("pos").toInt()),
			note.value("key").toInt(), static_cast<volume_t>(qBound(0, note.value("vel").toInt(DefaultVolume), int(MaxVolume))),
			static_cast<panning_t>(qBound(int(PanningLeft), note.value("pan").toInt(0), int(PanningRight)))), false);
	}
	clip->rearrangeAllNotes();
	clip->updateLength();
	emit clip->dataChanged();
	return AideResult(aide::describeClip(clip, AideDetail::Everything));
}

AideResult setSteps(Args args)
{
	AideResult error;
	auto* clip = find<MidiClip>(args, "clip", "a MIDI clip", error);
	if (!clip) { return error; }
	const QJsonArray steps = args.value("steps").toArray();
	if (steps.isEmpty() || steps.size() > 256) { return aideInvalid("`steps` lists 1 to 256 steps, each true or false, from the clip's first sixteenth."); }
	clip->addJournalCheckPoint();
	for (int step = 0; step < steps.size(); ++step)
	{
		const QJsonValue on = steps.at(step);
		clip->setStep(step, on.isBool() ? on.toBool() : on.toInt() != 0);
	}
	clip->updateLength();
	emit clip->dataChanged();
	return AideResult(aide::describeClip(clip, AideDetail::Everything));
}

} // namespace

void aideRemoveTrack(Track* track)
{
	removeTrack(track);
}

// Moves a track of the song to a place among its tracks, as the window does: its row moves with it.
void aideMoveTrack(Track* track, int index)
{
	TrackContainer* container = track->trackContainer();
	if (gui::getGUI() && gui::getGUI()->songEditor() && gui::getGUI()->songEditor()->m_editor)
	{
		gui::TrackContainerView* rows = gui::getGUI()->songEditor()->m_editor;
		for (gui::TrackView* view : rows->trackViews())
		{
			if (view->getTrack() == track)
			{
				rows->moveTrackView(view, index);
				return;
			}
		}
	}
	const auto& tracks = container->tracks();
	if (index >= 0 && index < static_cast<int>(tracks.size()) && tracks[index] != track) { container->moveTrack(track, index); }
}

void registerAideActuators(AideSurface& surface)
{
	// Controls: every knob, fader, switch and list in the program.

	surface.addActuator("set_control",
		"Sets one control: any value the `project` sensor lists with an `id`, such as a track's volume, an "
		"instrument's cutoff, an effect's wet/dry mix, a mute switch, the tempo. The value must lie between the "
		"control's `min` and `max` and is rounded to its `step`. For a `bool` control give true or false; for an "
		"`option` control give the option's name or its index.",
		{{"id", id("The control's id.")}, {"value", QJsonObject{{"description", "The new value."}}}},
		[](Args args) {
			AideResult error;
			auto* control = find<AutomatableModel>(args, "id", "a control", error);
			return control ? setControl(control, args.value("value")) : error;
		});

	surface.addActuator("set_controls",
		"Sets several controls at once, as `set_control` does for each. Stops at the first it cannot set.",
		{{"controls", QJsonObject{{"type", "array"}, {"description", "A list of `{id, value}`."}}}},
		[](Args args) {
			QJsonArray set;
			for (const QJsonValue each : args.value("controls").toArray())
			{
				AideResult error;
				auto* control = find<AutomatableModel>(each.toObject(), "id", "a control", error);
				const AideResult outcome = control ? setControl(control, each.toObject().value("value")) : error;
				if (!outcome.ok()) { return outcome; }
				set.append(outcome.value);
			}
			return AideResult(set);
		});

	// Playback.

	surface.addActuator("transport",
		"Starts, pauses or stops playback, so the user hears the project. `play` plays the song, `play_pattern` "
		"loops the current pattern of the pattern editor.",
		{{"action", choice("What to do.", {"play", "play_pattern", "pause", "stop"})},
			{"position", optional(ticks("Where in the song to play from."))}},
		[](Args args) {
			Song* song = Engine::getSong();
			const QString action = args.value("action").toString();
			if (args.contains("position")) { song->setPlayPos(args.value("position").toInt(), Song::PlayMode::Song); }
			if (action == "play")
			{
				if (!song->isPlaying() || song->playMode() != Song::PlayMode::Song) { song->playSong(); }
			}
			else if (action == "play_pattern") { song->playPattern(); }
			else if (action == "pause") { song->togglePause(); }
			else if (action == "stop") { song->stop(); }
			else { return aideInvalid("`action` is play, play_pattern, pause or stop."); }
			return AideResult(aide::describeTransport());
		});

	// Tracks.

	surface.addActuator("add_track",
		"Adds a track and answers with it, ids included. An `instrument` track plays notes through an instrument "
		"plugin (name one with `instrument`, from the `library` sensor; without one the track is silent until "
		"`load_instrument`). A `sample` track holds audio files. An `automation` track holds automation clips. A "
		"`pattern` track in the song is a new pattern of the pattern editor. With `in` set to `patterns`, the "
		"track is added to the pattern editor, where it gets one row of steps for each pattern. `undo` does not "
		"take the track away again: `remove_track` does.",
		{{"type", choice("The kind of track.", {"instrument", "sample", "automation", "pattern"})},
			{"name", optional(text("The track's name."))},
			{"instrument", optional(text("For an instrument track: the plugin to load."))},
			{"in", optional(choice("Where the track goes. The song unless said.", {"song", "patterns"}))}},
		[](Args args) {
			const QString type = args.value("type").toString();
			const QString plugin = args.value("instrument").toString();
			const bool inPatterns = args.value("in").toString("song") == "patterns";
			Track::Type kind;
			if (type == "instrument") { kind = Track::Type::Instrument; }
			else if (type == "sample") { kind = Track::Type::Sample; }
			else if (type == "automation") { kind = Track::Type::Automation; }
			else if (type == "pattern") { kind = Track::Type::Pattern; }
			else { return aideInvalid("`type` is instrument, sample, automation or pattern."); }
			if (kind == Track::Type::Pattern && inPatterns) { return aideInvalid("A pattern track belongs to the song."); }
			if (!plugin.isEmpty() && !hasInstrument(plugin)) { return aideInvalid(QString("LMMS has no instrument plugin named %1. The `library` sensor lists them.").arg(plugin)); }
			TrackContainer* container = inPatterns ? static_cast<TrackContainer*>(Engine::patternStore()) : Engine::getSong();
			// No undo step, here or where a track is removed or copied, as LMMS takes none when the user
			// does it. The only step there is to take is one of all the container's tracks, and undoing
			// that clears them and makes each again: the patterns lose their steps on the way.
			Track* track = Track::create(kind, container);
			if (auto* instrument = dynamic_cast<InstrumentTrack*>(track); instrument && !plugin.isEmpty())
			{
				instrument->loadInstrument(plugin);
			}
			if (args.contains("name")) { track->setName(args.value("name").toString()); }
			return AideResult(aide::describeTrack(track, AideDetail::Everything));
		});

	surface.addActuator("remove_track", "Removes a track and everything on it. `undo` does not bring it back.",
		{{"id", id("The track's id.")}},
		[](Args args) {
			AideResult error;
			auto* track = find<Track>(args, "id", "a track", error);
			if (!track) { return error; }
			removeTrack(track);
			return AideResult();
		});

	surface.addActuator("clone_track", "Copies a track, with its instrument, settings and clips, and answers with the copy. `undo` does not take the "
		"copy away again: `remove_track` does.",
		{{"id", id("The track's id.")}},
		[](Args args) {
			AideResult error;
			auto* track = find<Track>(args, "id", "a track", error);
			if (!track) { return error; }
			return AideResult(aide::describeTrack(track->clone(), AideDetail::Everything));
		});

	surface.addActuator("rename", "Names a track or a clip.",
		{{"id", id("The track's or clip's id.")}, {"name", text("The new name.")}},
		[](Args args) {
			JournallingObject* object = aide::objectOf(args.value("id"));
			const QString name = args.value("name").toString();
			if (auto* track = dynamic_cast<Track*>(object))
			{
				track->addJournalCheckPoint();
				track->setName(name);
			}
			else if (auto* clip = dynamic_cast<Clip*>(object))
			{
				clip->addJournalCheckPoint();
				clip->setName(name);
				emit clip->dataChanged();
			}
			else { return aideInvalid("`id` must be the id of a track or a clip."); }
			return AideResult();
		});

	surface.addActuator("load_instrument",
		"Puts an instrument plugin on an instrument track, replacing the one it has, and answers with the track "
		"and the new instrument's controls.",
		{{"track", id("The instrument track's id.")}, {"instrument", text("The plugin, from the `library` sensor.")}},
		[](Args args) {
			AideResult error;
			auto* track = find<InstrumentTrack>(args, "track", "an instrument track", error);
			if (!track) { return error; }
			const QString plugin = args.value("instrument").toString();
			if (!hasInstrument(plugin)) { return aideInvalid(QString("LMMS has no instrument plugin named %1. The `library` sensor lists them.").arg(plugin)); }
			track->addJournalCheckPoint();
			track->loadInstrument(plugin);
			return AideResult(aide::describeTrack(track, AideDetail::Everything));
		});

	surface.addActuator("load_file",
		"Loads a file into an instrument track: a preset (.xpf) replaces the instrument and its settings, and a "
		"sample or soundfont is loaded by the instrument that plays that kind of file. Or sets the audio file of "
		"a sample clip. A relative path is looked for under the samples and presets that came with LMMS, which "
		"the `library` sensor lists.",
		{{"target", id("An instrument track's id, or a sample clip's.")}, {"file", text("The file's path.")}},
		[](Args args) {
			const QString file = resolved(args.value("file").toString());
			if (file.isEmpty()) { return aideInvalid(QString("There is no file %1.").arg(args.value("file").toString())); }
			JournallingObject* target = aide::objectOf(args.value("target"));
			if (auto* clip = dynamic_cast<SampleClip*>(target))
			{
				clip->addJournalCheckPoint();
				clip->setSampleFile(file);
				return AideResult(aide::describeClip(clip, AideDetail::Everything));
			}
			auto* track = dynamic_cast<InstrumentTrack*>(target);
			if (!track) { return aideInvalid("`target` must be the id of an instrument track or of a sample clip."); }
			const QString extension = QFileInfo(file).suffix().toLower();
			track->addJournalCheckPoint();
			const ModelChange change;
			if (extension == "xpf" || extension == "xml")
			{
				DataFile preset(file);
				track->replaceInstrument(preset);
			}
			else
			{
				Instrument* instrument = track->instrument();
				if (!instrument || !instrument->descriptor()->supportsFileType(extension))
				{
					auto plugin = getPluginFactory()->pluginSupportingExtension(extension);
					if (plugin.isNull()) { return aideInvalid(QString("No instrument plays .%1 files.").arg(extension)); }
					instrument = track->loadInstrument(plugin.info.name(), &plugin.key);
				}
				if (!instrument) { return aideFailed("The instrument could not be loaded."); }
				instrument->loadFile(file);
			}
			return AideResult(aide::describeTrack(track, AideDetail::Everything));
		});

	// Clips and notes.

	surface.addActuator("add_clip",
		"Adds a clip to a track of the song and answers with it. On an instrument track it is an empty MIDI clip "
		"to fill with `set_notes`; on a sample track, a clip to give a `file`; on a pattern track, one playing of "
		"that pattern; on an automation track, an automation clip to fill with `set_automation`. Tracks of the "
		"pattern editor already have their clips.",
		{{"track", id("The track's id.")}, {"start", ticks("Where the clip starts.")},
			{"length", optional(ticks("How long it is. A MIDI clip grows to fit its notes."))},
			{"file", optional(text("For a sample track: the audio file."))}},
		[](Args args) {
			AideResult error;
			auto* track = find<Track>(args, "track", "a track", error);
			if (!track) { return error; }
			if (track->trackContainer() == Engine::patternStore()) { return aideInvalid("A track of the pattern editor has one clip for each pattern already."); }
			QString file;
			if (args.contains("file"))
			{
				file = resolved(args.value("file").toString());
				if (!QFileInfo::exists(file)) { return aideInvalid(QString("There is no file %1.").arg(args.value("file").toString())); }
			}
			track->addJournalCheckPoint();
			Clip* clip = track->createClip(TimePos(args.value("start").toInt()));
			if (!clip) { return aideInvalid("This track holds no clips."); }
			if (auto* sample = dynamic_cast<SampleClip*>(clip); sample && !file.isEmpty()) { sample->setSampleFile(file); }
			if (args.contains("length")) { clip->changeLength(TimePos(args.value("length").toInt())); }
			return AideResult(aide::describeClip(clip, AideDetail::Everything));
		});

	surface.addActuator("remove_clip", "Removes a clip from the song.",
		{{"id", id("The clip's id.")}},
		[](Args args) {
			AideResult error;
			auto* clip = find<Clip>(args, "id", "a clip", error);
			if (!clip) { return error; }
			if (clip->getTrack()->trackContainer() == Engine::patternStore()) { return aideInvalid("A clip of the pattern editor is removed with its pattern or its track. Clear it with `set_notes`."); }
			clip->getTrack()->addJournalCheckPoint();
			const ModelChange change;
			delete clip;
			return AideResult();
		});

	surface.addActuator("set_clip", "Moves a clip, changes its length, mutes it, or reverses a sample.",
		{{"id", id("The clip's id.")}, {"start", optional(ticks("Where it starts."))},
			{"length", optional(ticks("How long it is."))}, {"muted", optional(flag("Whether it is silent."))},
			{"reversed", optional(flag("Play a sample clip backwards."))}},
		[](Args args) {
			AideResult error;
			auto* clip = find<Clip>(args, "id", "a clip", error);
			if (!clip) { return error; }
			auto* sample = dynamic_cast<SampleClip*>(clip);
			if (args.contains("reversed") && (!sample || !args.value("reversed").isBool()))
			{
				return aideInvalid("reversed requires a sample clip and a boolean.");
			}
			clip->addJournalCheckPoint();
			if (args.contains("start")) { clip->movePosition(TimePos(args.value("start").toInt())); }
			if (args.contains("length")) { clip->changeLength(TimePos(args.value("length").toInt())); }
			if (args.contains("muted")) { clip->setMuted(args.value("muted").toBool()); }
			if (args.contains("reversed") && sample->sample().reversed() != args.value("reversed").toBool())
			{
				sample->sample().setReversed(args.value("reversed").toBool());
				sample->setStartTimeOffset(sample->length() - sample->startTimeOffset() - sample->sampleLength());
				emit sample->wasReversed();
				Engine::getSong()->setModified();
			}
			return AideResult(aide::describeClip(clip, AideDetail::NoNotes));
		});

	surface.addActuator("set_notes",
		"Writes the notes of a MIDI clip: a melody, a bass line, chords, a drum part. Each note is `{pos, key, "
		"len, vel, pan}`: `pos` and `len` in ticks from the clip's start (12 to a sixteenth, 48 to a quarter, 192 "
		"to a 4/4 bar), `key` a MIDI note number (60 is middle C), `vel` its loudness from 0 to 200 (100 unless "
		"said), `pan` from -100 to 100. Replaces the clip's notes unless `replace` is false.",
		{{"clip", id("The MIDI clip's id.")},
			{"notes", QJsonObject{{"type", "array"}, {"description", "The notes."}, {"items", QJsonObject{{"type", "object"}, {"properties", QJsonObject{
				{"pos", ticks("Where the note starts.")}, {"len", ticks("How long it lasts. A sixteenth unless said.")},
				{"key", number("The MIDI note number.", 0, 127, 1)}, {"vel", number("Loudness.", 0, 200, 1)},
				{"pan", number("Left to right.", -100, 100, 1)}}}}}}},
			{"replace", optional(flag("False adds to the notes already there."))}},
		setNotes);

	surface.addActuator("set_steps",
		"Sets which sixteenth-note steps of a clip sound: the step sequencer, for drums and anything else played "
		"as hits. `steps` is one true or false for each step from the clip's start, sixteen to a 4/4 bar; steps "
		"past the list are left as they are. Use it on the clips of the pattern editor's tracks.",
		{{"clip", id("The MIDI clip's id.")},
			{"steps", QJsonObject{{"type", "array"}, {"items", QJsonObject{{"type", "boolean"}}}, {"description", "One entry for each sixteenth."}}}},
		setSteps);

	surface.addActuator("set_automation",
		"Makes an automation clip move a control over time. `points` are `{pos, value}`, with `value` between the "
		"control's `min` and `max`; the control moves in a line from each point to the next. Replaces the clip's "
		"points unless `replace` is false.",
		{{"clip", id("The automation clip's id.")}, {"control", id("The id of the control it moves.")},
			{"points", QJsonObject{{"type", "array"}, {"description", "A list of `{pos, value}`."}}},
			{"replace", optional(flag("False adds to the points already there."))}},
		[](Args args) {
			AideResult error;
			auto* clip = find<AutomationClip>(args, "clip", "an automation clip", error);
			auto* control = clip ? find<AutomatableModel>(args, "control", "a control", error) : nullptr;
			if (!control) { return error; }
			const QJsonArray points = args.value("points").toArray();
			for (const QJsonValue point : points)
			{
				const double value = point.toObject().value("value").toDouble();
				if (value < control->minValue<float>() || value > control->maxValue<float>())
				{
					return aideInvalid(QString("The control goes from %1 to %2.").arg(control->minValue<float>()).arg(control->maxValue<float>()));
				}
			}
			clip->addJournalCheckPoint();
			clip->addObject(control);
			if (args.value("replace").toBool(true)) { clip->clear(); }
			for (const QJsonValue point : points)
			{
				clip->putValue(TimePos(point.toObject().value("pos").toInt()), point.toObject().value("value").toDouble(), false);
			}
			return AideResult(aide::describeClip(clip, AideDetail::Everything));
		});

	// The mixer and effects.

	surface.addActuator("add_mixer_channel",
		"Adds a channel to the mixer and answers with its index. Send a track to it by setting the track's "
		"`Mixer channel` control to that index.",
		{{"name", optional(text("The channel's name."))}},
		[](Args args) {
			Mixer* mixer = Engine::mixer();
			const int index = mixer->createChannel();
			if (args.contains("name")) { mixer->mixerChannel(index)->m_name = args.value("name").toString(); }
			refreshMixerView();
			return AideResult(aide::describeMixer(AideDetail::Everything).at(index));
		});

	surface.addActuator("remove_mixer_channel", "Removes a mixer channel. Tracks that used it go to the master channel.",
		{{"index", number("The channel's index. Not 0, the master.", 1, 127, 1)}},
		[](Args args) {
			const int index = args.value("index").toInt(-1);
			if (index < 1 || index >= Engine::mixer()->numChannels()) { return aideInvalid("`index` must be a channel other than the master."); }
			Engine::mixer()->deleteChannel(index);
			refreshMixerView();
			return AideResult();
		});

	surface.addActuator("rename_mixer_channel", "Names a mixer channel.",
		{{"index", number("The channel's index.", 0, 127, 1)}, {"name", text("The new name.")}},
		[](Args args) {
			const int index = args.value("index").toInt(-1);
			if (index < 0 || index >= Engine::mixer()->numChannels()) { return aideInvalid("The mixer has no such channel."); }
			Engine::mixer()->mixerChannel(index)->m_name = args.value("name").toString();
			refreshMixerView();
			return AideResult(aide::describeMixer(AideDetail::Outline).at(index));
		});

	surface.addActuator("set_send",
		"Sends one mixer channel's sound into another, by an amount, or stops sending it. Every channel sends to "
		"the master to begin with. The send's amount is afterwards a control of its own.",
		{{"from", number("The sending channel's index.", 1, 127, 1)}, {"to", number("The receiving channel's index.", 0, 127, 1)},
			{"amount", optional(number("How much is sent. All of it unless said.", 0, 1, 0.001))},
			{"remove", optional(flag("True stops the send."))}},
		[](Args args) {
			Mixer* mixer = Engine::mixer();
			const int from = args.value("from").toInt(-1), to = args.value("to").toInt(-1);
			if (from < 1 || from >= mixer->numChannels() || to < 0 || to >= mixer->numChannels() || from == to)
			{
				return aideInvalid("`from` and `to` must be two different channels of the mixer, and the master sends nowhere.");
			}
			if (args.value("remove").toBool()) { mixer->deleteChannelSend(from, to); }
			else if (!mixer->createChannelSend(from, to, qBound(0.0, args.value("amount").toDouble(1), 1.0)))
			{
				return aideInvalid("That send would make the sound go round in a loop.");
			}
			else if (args.contains("amount"))
			{
				mixer->channelSendModel(from, to)->setValue(qBound(0.0, args.value("amount").toDouble(1), 1.0));
			}
			refreshMixerView();
			return AideResult(aide::describeMixer(AideDetail::Outline).at(from));
		});

	surface.addActuator("add_effect",
		"Adds an effect plugin to the end of a mixer channel's effects, or of an instrument or sample track's own, and "
		"answers with the effect and its controls. Name the plugin from the `library` sensor.",
		{{"effect", text("The effect plugin.")},
			{"mixer_channel", optional(number("The mixer channel's index, 0 for the master.", 0, 127, 1))},
			{"track", optional(id("Or an instrument or sample track's id."))}},
		[](Args args) {
			AideResult error;
			EffectChain* chain = chainOf(args, error);
			if (!chain) { return error; }
			const QString plugin = args.value("effect").toString();
			auto keys = aide::effectKeys();
			const auto key = std::find_if(keys.begin(), keys.end(), [&](const auto& k) { return aide::effectId(k) == plugin; });
			if (key == keys.end()) { return aideInvalid("Unknown effect. Pull library with kind effects for plugin ids."); }
			Effect* effect = Effect::instantiate(key->desc->name, chain, &*key);
			if (!effect) { return aideFailed("The effect could not be loaded."); }
			chain->appendEffect(effect);
			chain->enabledModel().setValue(true);
			return AideResult(aide::describeEffect(effect, AideDetail::Everything));
		});

	surface.addActuator("remove_effect", "Removes an effect.",
		{{"id", id("The effect's id.")}},
		[](Args args) {
			AideResult error;
			auto* effect = find<Effect>(args, "id", "an effect", error);
			if (!effect) { return error; }
			if (!effect->effectChain()) { return aideFailed("That effect is on no channel."); }
			effect->effectChain()->removeEffect(effect);
			effect->deleteLater();
			return AideResult();
		});

	surface.addActuator("move_effect", "Moves an effect one place earlier or later among its channel's effects. Sound passes through them in order.",
		{{"id", id("The effect's id.")}, {"direction", choice("Which way.", {"earlier", "later"})}},
		[](Args args) {
			AideResult error;
			auto* effect = find<Effect>(args, "id", "an effect", error);
			if (!effect) { return error; }
			if (!effect->effectChain()) { return aideFailed("That effect is on no channel."); }
			if (args.value("direction").toString() == "earlier") { effect->effectChain()->moveUp(effect); }
			else { effect->effectChain()->moveDown(effect); }
			return AideResult();
		});

	// The project.

	surface.addActuator("undo", "Undoes the last change to the project, yours or the user's.", {},
		[](Args) {
			if (!Engine::projectJournal()->canUndo()) { return aideFailed("There is nothing to undo."); }
			Engine::projectJournal()->undo();
			return AideResult();
		});

	surface.addActuator("redo", "Does again the change that was last undone.", {},
		[](Args) {
			if (!Engine::projectJournal()->canRedo()) { return aideFailed("There is nothing to redo."); }
			Engine::projectJournal()->redo();
			return AideResult();
		});

	surface.addActuator("save_project",
		"Saves the project, to the file it has or to the one named. Ask the user before saving over their file.",
		{{"file", optional(text("Where to save it. Needed when the project has no file yet."))}},
		[](Args args) {
			Song* song = Engine::getSong();
			const QString file = args.value("file").toString();
			if (file.isEmpty() && song->projectFileName().isEmpty()) { return aideInvalid("The project has no file yet: name one."); }
			if (!(file.isEmpty() ? song->guiSaveProject() : song->guiSaveProjectAs(file))) { return aideFailed("The project could not be saved."); }
			return AideResult(QJsonObject{{"file", song->projectFileName()}});
		});

	surface.addActuator("new_project",
		"Closes the project and starts an empty one. The user's unsaved work is lost, so this is refused while "
		"the project has unsaved changes unless `discard_changes` is true: ask the user first.",
		{{"discard_changes", optional(flag("True when the user has agreed to lose the unsaved changes."))}},
		[](Args args) {
			if (Engine::getSong()->isModified() && !args.value("discard_changes").toBool())
			{
				return AideResult::refused("forbidden", "The project has unsaved changes. Ask the user, then save it or pass `discard_changes`.");
			}
			Engine::getSong()->createNewProject();
			return AideResult();
		});

	surface.addActuator("open_project",
		"Closes the project and opens another from a file. Refused while the project has unsaved changes unless "
		"`discard_changes` is true: ask the user first.",
		{{"file", text("The project file, .mmp or .mmpz.")},
			{"discard_changes", optional(flag("True when the user has agreed to lose the unsaved changes."))}},
		[](Args args) {
			const QString file = args.value("file").toString();
			if (!QFileInfo::exists(file)) { return aideInvalid(QString("There is no file %1.").arg(file)); }
			if (Engine::getSong()->isModified() && !args.value("discard_changes").toBool())
			{
				return AideResult::refused("forbidden", "The project has unsaved changes. Ask the user, then save it or pass `discard_changes`.");
			}
			Engine::getSong()->loadProject(file);
			return AideResult(QJsonObject{{"file", Engine::getSong()->projectFileName()}});
		});

	registerAideMotion(surface);
}

} // namespace lmms
