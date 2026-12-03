/*
 * AideDescribe.cpp - the project as JSON, for the cogent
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

#include "AideDescribe.h"

#include <QDir>
#include <QDirIterator>
#include <QDomDocument>
#include <QFileInfo>
#include <QSet>
#include <cmath>

#include "AudioBusHandle.h"
#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "ComboBoxModel.h"
#include "ConfigManager.h"
#include "Effect.h"
#include "EffectChain.h"
#include "Engine.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "PatternClip.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "PluginFactory.h"
#include "ProjectJournal.h"
#include "SampleClip.h"
#include "SampleTrack.h"
#include "Song.h"

namespace lmms::aide
{

namespace
{

// A float as JSON without the noise of its binary form: 0.1f is 0.1, not
// 0.10000000149011612.
double tidy(float value)
{
	if (!std::isfinite(value)) { return 0; }
	return QString::number(value, 'g', 6).toDouble();
}

const char* typeName(Track::Type type)
{
	switch (type)
	{
		case Track::Type::Instrument: return "instrument";
		case Track::Type::Pattern: return "pattern";
		case Track::Type::Sample: return "sample";
		case Track::Type::Automation: return "automation";
		case Track::Type::HiddenAutomation: return "hidden_automation";
		default: return "other";
	}
}

// True when a clip or an effect lies between `model` and `owner`: its
// controls belong to that clip's or effect's own description.
bool describedElsewhere(const QObject* model, const QObject* owner)
{
	for (const QObject* each = model->parent(); each && each != owner; each = each->parent())
	{
		if (qobject_cast<const Clip*>(each) || qobject_cast<const Effect*>(each)) { return true; }
	}
	return false;
}

// The names from `owner` down to the control: "Envelope > Attack".
QString pathOf(const AutomatableModel* model, const QObject* owner)
{
	QStringList names{model->displayName()};
	for (const QObject* each = model->parent(); each && each != owner; each = each->parent())
	{
		const auto* named = qobject_cast<const Model*>(each);
		if (named && !named->displayName().isEmpty() && named->displayName() != names.first())
		{
			names.prepend(named->displayName());
		}
	}
	names.removeAll(QString());
	return names.join(" > ");
}

QJsonObject describeTracks(const TrackContainer* container, AideDetail detail, QJsonArray& into)
{
	for (Track* track : container->tracks())
	{
		if (track->type() != Track::Type::HiddenAutomation) { into.append(describeTrack(track, detail)); }
	}
	return {};
}

void listFiles(const QString& root, const QStringList& filters, QJsonArray& into, int limit)
{
	QDirIterator files(root, filters, QDir::Files, QDirIterator::Subdirectories);
	QStringList found;
	while (files.hasNext() && found.size() < limit) { found.append(QDir(root).relativeFilePath(files.next())); }
	found.sort();
	for (const QString& file : found) { into.append(file); }
}

} // namespace

qint64 idOf(const JournallingObject* object)
{
	return object ? static_cast<qint64>(object->id()) : 0;
}

JournallingObject* objectOf(const QJsonValue& id)
{
	if (!id.isDouble()) { return nullptr; }
	return Engine::projectJournal()->journallingObject(static_cast<jo_id_t>(id.toDouble()));
}

QJsonObject describeControl(AutomatableModel* model, const QObject* owner)
{
	QJsonObject control{{"id", idOf(model)}, {"name", owner ? pathOf(model, owner) : model->fullDisplayName()}};
	const float value = model->value<float>();
	if (dynamic_cast<BoolModel*>(model))
	{
		control.insert("type", "bool");
		control.insert("value", value != 0);
		return control;
	}
	if (auto* list = dynamic_cast<ComboBoxModel*>(model))
	{
		QJsonArray options;
		for (int option = 0; option < list->size(); ++option) { options.append(list->itemText(option)); }
		control.insert("type", "option");
		control.insert("value", static_cast<int>(value));
		control.insert("options", options);
		return control;
	}
	const bool whole = dynamic_cast<IntModel*>(model) != nullptr;
	control.insert("type", whole ? "int" : "float");
	control.insert("value", tidy(value));
	control.insert("min", tidy(model->minValue<float>()));
	control.insert("max", tidy(model->maxValue<float>()));
	control.insert("step", tidy(model->step<float>()));
	const QString shown = model->displayValue(value);
	if (!shown.isEmpty() && shown != QString::number(value)) { control.insert("shown", shown); }
	if (model->isAutomatedOrControlled()) { control.insert("automated", true); }
	return control;
}

QJsonArray describeControls(QObject* owner)
{
	QJsonArray controls;
	for (AutomatableModel* model : owner->findChildren<AutomatableModel*>())
	{
		if (!describedElsewhere(model, owner)) { controls.append(describeControl(model, owner)); }
	}
	return controls;
}

QJsonObject describeClip(Clip* clip, AideDetail detail)
{
	QJsonObject described{{"id", idOf(clip)}, {"start", clip->startPosition().getTicks()},
		{"length", clip->length().getTicks()}, {"muted", clip->isMuted()}};
	if (!clip->name().isEmpty()) { described.insert("name", clip->name()); }
	if (auto* midi = dynamic_cast<MidiClip*>(clip))
	{
		described.insert("kind", "midi");
		// A beat clip is a row of steps, as in the pattern editor; a melody clip is a piano roll.
		described.insert("form", midi->type() == MidiClip::Type::BeatClip ? "steps" : "melody");
		described.insert("note_count", static_cast<int>(midi->notes().size()));
		if (detail < AideDetail::NoNotes)
		{
			QJsonArray notes;
			for (const Note* note : midi->notes())
			{
				notes.append(QJsonObject{{"pos", note->pos().getTicks()}, {"len", note->length().getTicks()},
					{"key", note->key()}, {"vel", note->getVolume()}, {"pan", note->getPanning()}});
			}
			described.insert("notes", notes);
		}
	}
	else if (auto* sample = dynamic_cast<SampleClip*>(clip))
	{
		described.insert("kind", "sample");
		described.insert("file", sample->sampleFile());
	}
	else if (auto* pattern = dynamic_cast<PatternClip*>(clip))
	{
		described.insert("kind", "pattern");
		described.insert("pattern", pattern->patternIndex());
	}
	else if (auto* automation = dynamic_cast<AutomationClip*>(clip))
	{
		described.insert("kind", "automation");
		QJsonArray targets;
		for (const auto& target : automation->objects())
		{
			if (target) { targets.append(idOf(target)); }
		}
		described.insert("controls", targets);
		if (detail < AideDetail::NoNotes)
		{
			QJsonArray points;
			const auto& map = automation->getTimeMap();
			for (auto point = map.begin(); point != map.end(); ++point)
			{
				points.append(QJsonObject{{"pos", point.key()}, {"value", tidy(point.value().getInValue())}});
			}
			described.insert("points", points);
		}
	}
	return described;
}

QJsonObject describeEffect(Effect* effect, AideDetail detail)
{
	QJsonObject described{{"id", idOf(effect)}, {"plugin", effect->descriptor()->name},
		{"name", effect->displayName()}, {"enabled", effect->isEnabled()}};
	if (detail < AideDetail::NoControls) { described.insert("controls", describeControls(effect)); }
	return described;
}

QJsonArray describeEffects(EffectChain* chain, AideDetail detail)
{
	QJsonArray effects;
	if (!chain) { return effects; }
	for (Effect* effect : chain->effects()) { effects.append(describeEffect(effect, detail)); }
	return effects;
}

QJsonObject describeTrack(Track* track, AideDetail detail)
{
	const bool inPatterns = track->trackContainer() == Engine::patternStore();
	QJsonObject described{{"id", idOf(track)}, {"type", typeName(track->type())}, {"name", track->name()},
		{"muted", track->isMuted()}, {"solo", track->isSolo()}};
	if (auto* instrument = dynamic_cast<InstrumentTrack*>(track))
	{
		if (instrument->instrument())
		{
			const QString plugin = instrument->instrument()->descriptor()->name;
			described.insert("instrument", plugin);
			// The file an instrument plays is not a control. The instruments that
			// play one keep it in their settings as `src`.
			static const QSet<QString> playsAFile{"audiofileprocessor", "slicert", "patman", "gigplayer", "sf2player"};
			if (playsAFile.contains(plugin))
			{
				QDomDocument document;
				QDomElement parent = document.createElement("instrument");
				described.insert("file", instrument->instrument()->saveState(document, parent).attribute("src"));
			}
		}
		described.insert("mixer_channel", instrument->mixerChannelModel()->value());
		if (detail < AideDetail::Outline)
		{
			described.insert("effects", describeEffects(instrument->audioBusHandle()->effects(), detail));
		}
	}
	else if (auto* sample = dynamic_cast<SampleTrack*>(track))
	{
		described.insert("mixer_channel", sample->mixerChannelModel()->value());
	}
	else if (auto* pattern = dynamic_cast<PatternTrack*>(track))
	{
		described.insert("pattern", pattern->patternIndex());
	}
	if (detail < AideDetail::NoControls) { described.insert("controls", describeControls(track)); }
	if (detail < AideDetail::Outline)
	{
		QJsonArray clips;
		for (Clip* clip : track->getClips())
		{
			QJsonObject each = describeClip(clip, detail);
			// A track of the pattern editor has one clip for each pattern, in order.
			if (inPatterns) { each.insert("pattern", clips.size()); }
			clips.append(each);
		}
		described.insert("clips", clips);
	}
	else
	{
		described.insert("clip_count", static_cast<int>(track->getClips().size()));
	}
	return described;
}

QJsonArray describeMixer(AideDetail detail)
{
	Mixer* mixer = Engine::mixer();
	QJsonArray channels;
	for (int index = 0; index < mixer->numChannels(); ++index)
	{
		MixerChannel* channel = mixer->mixerChannel(index);
		QJsonObject described{{"index", index}, {"name", channel->m_name}};
		if (index == 0) { described.insert("master", true); }
		described.insert("volume", describeControl(&channel->m_volumeModel));
		described.insert("mute", describeControl(&channel->m_muteModel));
		described.insert("solo", describeControl(&channel->m_soloModel));
		QJsonArray sends;
		for (MixerRoute* route : channel->m_sends)
		{
			sends.append(QJsonObject{{"to", static_cast<int>(route->receiverIndex())},
				{"amount", describeControl(route->amount())}});
		}
		described.insert("sends", sends);
		if (detail < AideDetail::Outline) { described.insert("effects", describeEffects(&channel->m_fxChain, detail)); }
		channels.append(described);
	}
	return channels;
}

QJsonObject describeTransport()
{
	Song* song = Engine::getSong();
	const char* mode = "none";
	switch (song->playMode())
	{
		case Song::PlayMode::Song: mode = "song"; break;
		case Song::PlayMode::Pattern: mode = "pattern"; break;
		case Song::PlayMode::MidiClip: mode = "clip"; break;
		case Song::PlayMode::AutomationClip: mode = "automation"; break;
		default: break;
	}
	return {{"playing", song->isPlaying()}, {"paused", song->isPaused()}, {"mode", mode},
		{"position", song->getPlayPos().getTicks()}, {"song_position", song->getPlayPos(Song::PlayMode::Song).getTicks()},
		{"tempo", song->getTempo()}, {"length_bars", song->length()}};
}

QJsonObject describeProject(AideDetail detail)
{
	Song* song = Engine::getSong();
	QJsonObject project{{"file", song->projectFileName()}, {"modified", song->isModified()},
		{"ticks_per_bar", song->ticksPerBar()}, {"ticks_per_quarter", DefaultTicksPerBar / 4},
		{"length_bars", song->length()},
		{"tempo", describeControl(&song->tempoModel())},
		{"time_signature", QJsonObject{
			{"numerator", describeControl(&song->getTimeSigModel().numeratorModel())},
			{"denominator", describeControl(&song->getTimeSigModel().denominatorModel())}}},
		{"can_undo", Engine::projectJournal()->canUndo()}, {"can_redo", Engine::projectJournal()->canRedo()}};
	// The master volume and pitch, and whatever else belongs to the song itself.
	QJsonArray songControls;
	for (AutomatableModel* model : song->findChildren<AutomatableModel*>(QString(), Qt::FindDirectChildrenOnly))
	{
		if (model != &song->tempoModel()) { songControls.append(describeControl(model, song)); }
	}
	project.insert("controls", songControls);
	QJsonArray tracks, patternTracks;
	describeTracks(song, detail, tracks);
	describeTracks(Engine::patternStore(), detail, patternTracks);
	project.insert("tracks", tracks);
	// The pattern editor: each of its tracks has one row of steps for each pattern,
	// and a pattern track of the song places a pattern in time.
	project.insert("patterns", QJsonObject{{"count", Engine::patternStore()->numOfPatterns()},
		{"current", Engine::patternStore()->currentPattern()}, {"tracks", patternTracks}});
	project.insert("mixer", describeMixer(detail));
	project.insert("transport", describeTransport());
	if (detail != AideDetail::Everything)
	{
		// What a relay message had no room for. A cogent that needs it has to wait for a way to ask.
		QJsonArray omitted{"notes and automation points"};
		if (detail >= AideDetail::NoControls) { omitted.append("controls of tracks, instruments and effects"); }
		if (detail >= AideDetail::Outline) { omitted.append("clips and effects"); }
		project.insert("omitted", omitted);
	}
	return project;
}

QJsonObject describeLibrary()
{
	QJsonArray instruments, effects;
	for (const Plugin::Descriptor* plugin : getPluginFactory()->descriptors(Plugin::Type::Instrument))
	{
		instruments.append(QJsonObject{{"plugin", plugin->name}, {"name", plugin->displayName},
			{"description", plugin->description}});
	}
	for (const Plugin::Descriptor* plugin : getPluginFactory()->descriptors(Plugin::Type::Effect))
	{
		// LADSPA, LV2 and VST effects are found through their host plugin, whose
		// own key names one of them: not offered until an actuator can name it.
		if (plugin->subPluginFeatures) { continue; }
		effects.append(QJsonObject{{"plugin", plugin->name}, {"name", plugin->displayName},
			{"description", plugin->description}});
	}
	QJsonArray samples, presets;
	const QStringList audio{"*.wav", "*.ogg", "*.flac", "*.ds", "*.mp3", "*.aiff", "*.aif"};
	listFiles(ConfigManager::inst()->factorySamplesDir(), audio, samples, 2000);
	listFiles(ConfigManager::inst()->factoryPresetsDir(), {"*.xpf", "*.xml", "*.xiz"}, presets, 2000);
	// The folders as real paths: LMMS's own name for its data is a Qt search path.
	const auto folder = [](const QString& path) { return QFileInfo(path).canonicalFilePath(); };
	return {{"instruments", instruments}, {"effects", effects},
		{"samples_dir", folder(ConfigManager::inst()->factorySamplesDir())}, {"samples", samples},
		{"presets_dir", folder(ConfigManager::inst()->factoryPresetsDir())}, {"presets", presets},
		{"user_samples_dir", folder(ConfigManager::inst()->userSamplesDir())}};
}

QJsonObject describeObject(JournallingObject* object)
{
	QJsonObject described{{"id", idOf(object)}, {"kind", object->nodeName()}};
	if (auto* control = dynamic_cast<AutomatableModel*>(object))
	{
		described = describeControl(control);
		described.insert("kind", "control");
		// The track or effect it belongs to.
		for (QObject* each = control->parent(); each; each = each->parent())
		{
			auto* owner = dynamic_cast<JournallingObject*>(each);
			if (owner && (dynamic_cast<Track*>(each) || dynamic_cast<Effect*>(each)))
			{
				described.insert("of", QJsonObject{{"id", idOf(owner)}, {"kind", owner->nodeName()},
					{"name", qobject_cast<Model*>(each)->displayName()}});
				break;
			}
		}
	}
	else if (auto* clip = dynamic_cast<Clip*>(object))
	{
		described = describeClip(clip, AideDetail::Everything);
		described.insert("track", QJsonObject{{"id", idOf(clip->getTrack())}, {"name", clip->getTrack()->name()}});
	}
	else if (auto* track = dynamic_cast<Track*>(object))
	{
		described = describeTrack(track, AideDetail::Outline);
		described.insert("kind", "track");
	}
	else if (auto* container = dynamic_cast<TrackContainer*>(object))
	{
		QJsonArray tracks;
		for (Track* each : container->tracks())
		{
			tracks.append(QJsonObject{{"id", idOf(each)}, {"name", each->name()}, {"type", typeName(each->type())}});
		}
		described.insert("kind", container == Engine::patternStore() ? "pattern_tracks" : "song_tracks");
		described.insert("tracks", tracks);
	}
	else if (auto* named = dynamic_cast<Model*>(object))
	{
		if (!named->displayName().isEmpty()) { described.insert("name", named->displayName()); }
	}
	return described;
}

} // namespace lmms::aide
