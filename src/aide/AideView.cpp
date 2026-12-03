/*
 * AideView.cpp - what the user has in front of them, for the cogent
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

#include <QMdiArea>
#include <QSet>
#include <QTimer>

#include "AideChatView.h"
#include "AideDescribe.h"
#include "AideSurface.h"
#include "AutomationClip.h"
#include "AutomationEditor.h"
#include "ClipView.h"
#include "ControllerRackView.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "InstrumentTrack.h"
#include "InstrumentTrackWindow.h"
#include "MainWindow.h"
#include "MicrotunerConfig.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "MixerChannelView.h"
#include "MixerView.h"
#include "Note.h"
#include "PatternEditor.h"
#include "PatternStore.h"
#include "PatternTrack.h"
#include "PianoRoll.h"
#include "ProjectNotes.h"
#include "SampleTrack.h"
#include "SampleTrackWindow.h"
#include "Song.h"
#include "SongEditor.h"
#include "SubWindow.h"
#include "TimePos.h"

namespace lmms
{

namespace
{

using namespace gui;

// A selection can be the whole song: the first of it is listed, and all of it counted.
const int MostListed = 50;

QJsonObject seenClip(Clip* clip)
{
	QJsonObject seen = aide::describeClip(clip, AideDetail::NoNotes);
	// An automation clip of the song itself, as the tempo's is, is on no track.
	if (Track* track = clip->getTrack())
	{
		seen.insert("track", QJsonObject{{"id", aide::idOf(track)}, {"name", track->name()}});
	}
	return seen;
}

bool isOpen(QMdiSubWindow* window)
{
	QWidget* inside = window->widget();
	if (!inside) { return false; }
	// A window the user pulled out of LMMS's own is hidden there and shown by itself.
	const auto* sub = qobject_cast<SubWindow*>(window);
	if (sub && sub->isDetached()) { return inside->isVisible() && !inside->isMinimized(); }
	return window->isVisible() && !window->isMinimized();
}

QJsonObject seenWindow(QWidget* inside)
{
	GuiApplication* gui = getGUI();
	QJsonObject seen;
	QString kind = "other";
	if (inside == gui->songEditor()) { kind = "song_editor"; }
	else if (inside == gui->patternEditor()) { kind = "pattern_editor"; }
	else if (inside == gui->pianoRoll()) { kind = "piano_roll"; }
	else if (inside == gui->automationEditor()) { kind = "automation_editor"; }
	else if (inside == gui->mixerView()) { kind = "mixer"; }
	else if (inside == gui->getProjectNotes()) { kind = "project_notes"; }
	else if (inside == gui->getControllerRackView()) { kind = "controller_rack"; }
	else if (inside == gui->getMicrotunerConfig()) { kind = "microtuner"; }
	else if (inside == gui->getAideChatView()) { kind = "cogent_chat"; }
	else if (auto* instrument = dynamic_cast<InstrumentTrackWindow*>(inside))
	{
		kind = "instrument";
		if (InstrumentTrack* track = instrument->model())
		{
			seen.insert("track", QJsonObject{{"id", aide::idOf(track)}, {"name", track->name()}});
		}
	}
	else if (auto* sample = dynamic_cast<SampleTrackWindow*>(inside))
	{
		kind = "sample_track";
		if (SampleTrack* track = sample->model())
		{
			seen.insert("track", QJsonObject{{"id", aide::idOf(track)}, {"name", track->name()}});
		}
	}
	seen.insert("window", kind);
	// An effect's or a plugin's own window is known by its title alone.
	if (!inside->windowTitle().isEmpty()) { seen.insert("title", inside->windowTitle()); }
	return seen;
}

void addSelectedClips(TrackContainerView* editor, QJsonObject& seen)
{
	QJsonArray clips;
	int count = 0;
	for (selectableObject* each : editor->selectedObjects())
	{
		auto* view = dynamic_cast<ClipView*>(each);
		if (!view || !view->getClip()) { continue; }
		if (++count <= MostListed) { clips.append(seenClip(view->getClip())); }
	}
	seen.insert("selected_clips", clips);
	seen.insert("selected_clip_count", count);
}

QJsonObject seenInSongEditor(SongEditor* editor)
{
	QJsonObject seen;
	// Counted from 1 as LMMS shows them, and as a pull of the project takes them.
	const int perBar = TimePos::ticksPerBar();
	const int first = editor->currentPosition().getTicks();
	const float across = qMax(0, editor->width() - editor->trackHeadWidth());
	const int last = first + qMax(0, static_cast<int>(across / qMax(1.f, editor->pixelsPerBar()) * perBar) - 1);
	seen.insert("bars", QJsonArray{first / perBar + 1, last / perBar + 1});
	addSelectedClips(editor, seen);
	return seen;
}

QJsonObject seenInPatternEditor()
{
	const int pattern = Engine::patternStore()->currentPattern();
	QJsonObject seen{{"pattern", pattern}};
	if (PatternTrack* track = PatternTrack::findPatternTrack(pattern)) { seen.insert("name", track->name()); }
	return seen;
}

QJsonObject seenInPianoRoll(PianoRollWindow* window)
{
	// The piano roll edits a clip of the project; only what it shows is asked of it here.
	auto* clip = const_cast<MidiClip*>(window->currentMidiClip());
	if (!clip) { return {}; }
	QJsonArray notes;
	int count = 0;
	for (const Note* note : clip->notes())
	{
		if (!note->selected()) { continue; }
		if (++count <= MostListed)
		{
			notes.append(QJsonObject{{"pos", note->pos().getTicks()}, {"len", note->length().getTicks()},
				{"key", note->key()}});
		}
	}
	return {{"clip", seenClip(clip)}, {"selected_notes", notes}, {"selected_note_count", count}};
}

QJsonObject seenInAutomationEditor(AutomationEditorWindow* window)
{
	auto* clip = const_cast<AutomationClip*>(window->currentClip());
	return clip ? QJsonObject{{"clip", seenClip(clip)}} : QJsonObject{};
}

QJsonObject seenInMixer(MixerView* view)
{
	MixerChannelView* channel = view->currentMixerChannel();
	if (!channel || channel->channelIndex() >= Engine::mixer()->numChannels()) { return {}; }
	return {{"channel", QJsonObject{{"index", channel->channelIndex()},
		{"name", Engine::mixer()->mixerChannel(channel->channelIndex())->m_name}}}};
}

QJsonObject seenView()
{
	GuiApplication* gui = getGUI();
	if (!gui || !gui->mainWindow()) { return {}; }
	QJsonArray windows;
	QSet<QString> open;
	// The area lists them from the back.
	const auto stacked = gui->mainWindow()->workspace()->subWindowList(QMdiArea::StackingOrder);
	for (auto window = stacked.crbegin(); window != stacked.crend(); ++window)
	{
		if (!isOpen(*window)) { continue; }
		const QJsonObject seen = seenWindow((*window)->widget());
		open.insert(seen.value("window").toString());
		windows.append(seen);
	}
	QJsonObject view{{"windows", windows}};
	// Only an editor the user can see is part of what they see.
	if (open.contains("song_editor")) { view.insert("song_editor", seenInSongEditor(gui->songEditor()->m_editor)); }
	if (open.contains("pattern_editor")) { view.insert("pattern_editor", seenInPatternEditor()); }
	if (open.contains("piano_roll")) { view.insert("piano_roll", seenInPianoRoll(gui->pianoRoll())); }
	if (open.contains("automation_editor"))
	{
		view.insert("automation_editor", seenInAutomationEditor(gui->automationEditor()));
	}
	if (open.contains("mixer")) { view.insert("mixer", seenInMixer(gui->mixerView())); }
	return view;
}

/*! Says when what the user sees has changed.
 *
 *  LMMS has no signal for a selection, and its windows report in a dozen
 *  different ways, so this looks four times a second and compares. What it
 *  compares is small: the windows, and what is selected in them.
 */
class AideViewWatcher : public QObject
{
public:
	explicit AideViewWatcher(AideSurface& surface) :
		QObject(&surface),
		m_surface(surface)
	{
		m_timer.setInterval(250);
		connect(&m_timer, &QTimer::timeout, this, &AideViewWatcher::look);
		m_timer.start();
	}

private:
	void look()
	{
		// While a project loads, its windows are between two states.
		if (!m_surface.sensorEnabled("view") || Engine::getSong()->isLoadingProject()) { return; }
		const QJsonObject view = seenView();
		if (view == m_seen) { return; }
		m_seen = view;
		m_surface.sensorChanged("view");
	}

	AideSurface& m_surface;
	QJsonObject m_seen;
	QTimer m_timer;
};

} // namespace

void registerAideView(AideSurface& surface)
{
	// LMMS without its window shows nothing.
	if (!getGUI()) { return; }
	surface.registerSensor("view",
		"What the user has in front of them, which the project does not say. `windows` are the open ones, the "
		"front one first: `song_editor`, `pattern_editor`, `piano_roll`, `automation_editor`, `mixer`, an "
		"`instrument` or `sample_track` with its `track`, and others by `title`. `cogent_chat` is the chat with "
		"you, so when the user has just written to you, what they were looking at is the window after it. Each "
		"editor that is open says what it shows: `song_editor` the `bars` in view and the `selected_clips`, "
		"`pattern_editor` its `pattern`, `piano_roll` its `clip` and the `selected_notes`, `automation_editor` "
		"its `clip`, and `mixer` the selected `channel`. Clips, tracks and channels have the ids the project "
		"gives them. \"This clip\", \"these notes\" or \"what I selected\" in the chat means what is here. Pushed "
		"each time any of it changes, as often as four times a second: `configure_sensor` slows it or turns it "
		"off.",
		250, [] { return QJsonValue(seenView()); });
	new AideViewWatcher(surface);
}

} // namespace lmms
