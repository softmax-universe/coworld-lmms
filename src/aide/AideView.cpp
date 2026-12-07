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

#include <QAbstractButton>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCursor>
#include <QMdiArea>
#include <QMenu>
#include <QMenuBar>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QToolButton>

#include "AideChatView.h"
#include "AideDescribe.h"
#include "AideSurface.h"
#include "AutomationClip.h"
#include "AutomationEditor.h"
#include "ClipView.h"
#include "ControllerRackView.h"
#include "Effect.h"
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
#include "ModelView.h"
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
#include "TrackView.h"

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

// The tools the user has in hand in an editor: of each set of which one is chosen, as the draw, erase and
// select modes are, the chosen one, by the name on its button.
QJsonArray toolsInHand(QWidget* editor)
{
	QJsonArray tools;
	for (const QAction* action : editor->findChildren<QAction*>())
	{
		if (action->actionGroup() && action->isChecked()) { tools.append(aide::plainText(action->text())); }
	}
	return tools;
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
	seen.insert("tools", toolsInHand(getGUI()->songEditor()));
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
	return {{"clip", seenClip(clip)}, {"selected_notes", notes}, {"selected_note_count", count},
		{"tools", toolsInHand(window)}};
}

QJsonObject seenInAutomationEditor(AutomationEditorWindow* window)
{
	auto* clip = const_cast<AutomationClip*>(window->currentClip());
	return clip ? QJsonObject{{"clip", seenClip(clip)}, {"tools", toolsInHand(window)}} : QJsonObject{};
}

QJsonObject seenMenu(QMenu* menu, const QAction* item)
{
	// A menu that opens under the pointer, as a knob's does, has no name.
	QJsonObject seen{{"menu", aide::plainText(menu->menuAction()->text())}};
	if (item && !item->isSeparator()) { seen.insert("item", aide::plainText(item->text())); }
	QJsonArray items;
	for (const QAction* each : menu->actions())
	{
		if (!each->isSeparator() && each->isVisible() && items.size() < MostListed) { items.append(aide::plainText(each->text())); }
	}
	seen.insert("items", items);
	return seen;
}

// What is the same for as long as the thing is the same thing: a control without the value it has now.
QJsonObject steady(QJsonObject control)
{
	control.remove("value");
	control.remove("shown");
	return control;
}

// Two descriptions of one thing are equal in this: each thing by its id alone, without what a window or a
// tool tip says of it at the moment.
QJsonObject keyOf(QJsonObject seen)
{
	seen.remove("how");
	seen.remove("title");
	seen.remove("tip");
	for (const char* each : {"control", "clip", "track", "effect"})
	{
		if (seen.contains(each)) { seen.insert(each, seen.value(each).toObject().value("id")); }
	}
	if (seen.contains("menu")) { seen.insert("menu", seen.value("menu").toObject().value("menu")); }
	return seen;
}

// True when a description names something of its own, and not only the window it is in.
bool named(const QJsonObject& seen)
{
	for (const char* each : {"control", "clip", "track", "effect", "mixer_channel", "tool", "menu"})
	{
		if (seen.contains(each)) { return true; }
	}
	return false;
}

/*! What the user points at and clicks, so that "this knob" or "this menu" in
 *  the chat has something to mean.
 *
 *  LMMS is asked what lies under the pointer; nothing of the screen is read.
 *  A thing counts once the pointer has rested on it, or a button was pressed
 *  on it, or it is a menu that is open. The chat window itself is left out:
 *  the user goes there to write about what they looked at before.
 */
class AideAttention : public QObject
{
public:
	explicit AideAttention(QObject* parent) :
		QObject(parent)
	{
		qApp->installEventFilter(this);
		connect(Engine::getSong(), &Song::projectLoaded, this, [this] {
			// Every id is new.
			m_recent = {};
			m_resting = {};
		});
	}

	// Four times a second.
	void look()
	{
		m_pointer = {};
		if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget()))
		{
			note("opened", {{"menu", seenMenu(menu, menu->activeAction())}, {"window", "main"}});
			m_resting = {};
			return;
		}
		const QPoint where = QCursor::pos();
		QWidget* under = QApplication::widgetAt(where);
		// With another program in front, the pointer is on that one.
		if (under && QGuiApplication::applicationState() == Qt::ApplicationActive)
		{
			m_pointer = aide::describeWidget(under, where);
		}
		if (!named(m_pointer)) { m_resting = {}; }
		else if (keyOf(m_pointer) != keyOf(m_resting))
		{
			m_resting = m_pointer;
			m_rested = 1;
		}
		// What the user has just clicked they rest on next: it stays clicked.
		else if (++m_rested == TicksToRest && (m_recent.isEmpty() || keyOf(m_recent.at(0).toObject()) != keyOf(m_pointer)))
		{
			note("pointed_at", m_pointer);
		}
	}

	const QJsonObject& pointer() const { return m_pointer; }
	const QJsonArray& recent() const { return m_recent; }

protected:
	bool eventFilter(QObject* watched, QEvent* event) override
	{
		if (event->type() == QEvent::MouseButtonPress && watched->isWidgetType())
		{
			const auto* press = static_cast<QMouseEvent*>(event);
			const QPoint where = press->globalPosition().toPoint();
			// Qt offers one press to the widget under the pointer and then to each widget around it.
			if (press->timestamp() != m_pressedAt || where != m_pressedWhere)
			{
				m_pressedAt = press->timestamp();
				m_pressedWhere = where;
				const QJsonObject seen = aide::describeWidget(static_cast<QWidget*>(watched), where);
				if (!seen.isEmpty()) { note("clicked", seen); }
			}
		}
		return false;
	}

private:
	static constexpr int TicksToRest = 2;
	static constexpr int MostRecent = 5;

	// Puts a thing first among the recent ones, where it stands once.
	void note(const char* how, QJsonObject seen)
	{
		const QJsonObject key = keyOf(seen);
		seen.insert("how", how);
		QJsonArray recent{seen};
		for (const auto each : m_recent)
		{
			if (recent.size() < MostRecent && keyOf(each.toObject()) != key) { recent.append(each); }
		}
		m_recent = recent;
	}

	QJsonObject m_pointer;
	QJsonObject m_resting;
	int m_rested = 0;
	QJsonArray m_recent;
	quint64 m_pressedAt = 0;
	QPoint m_pressedWhere;
};

AideAttention* s_attention = nullptr;

QJsonObject seenInMixer(MixerView* view)
{
	MixerChannelView* channel = view->currentMixerChannel();
	if (!channel || channel->channelIndex() >= Engine::mixer()->numChannels()) { return {}; }
	return {{"channel", QJsonObject{{"index", channel->channelIndex()},
		{"name", Engine::mixer()->mixerChannel(channel->channelIndex())->m_name}}}};
}

} // namespace

QString aide::plainText(QString text)
{
	// A tool tip may be marked up, and an action's text marks the key that chooses it.
	static const QRegularExpression markup("<[^>]*>");
	return text.remove(markup).remove('&').simplified();
}

QJsonObject aide::describeWindow(QWidget* inside)
{
	return seenWindow(inside);
}

QJsonObject aide::describeWidget(QWidget* widget, const QPoint& where)
{
	GuiApplication* gui = getGUI();
	if (!gui || !widget) { return {}; }
	QJsonObject seen;
	QString tip, part;
	const auto add = [&seen](const char* key, const QJsonObject& what) {
		if (!seen.contains(key)) { seen.insert(key, what); }
	};
	// From the widget itself outwards: a knob, in an effect, in a mixer channel, in the mixer's window.
	for (QWidget* each = widget; each; each = each->parentWidget())
	{
		if (each == gui->getAideChatView()) { return {}; }
		if (tip.isEmpty()) { tip = plainText(each->toolTip()); }
		const QString type = each->metaObject()->className();
		if (part.isEmpty() && type.startsWith("lmms::gui::")) { part = type.mid(11); }
		auto* view = dynamic_cast<ModelView*>(each);
		Model* model = view ? view->model() : nullptr;
		if (auto* menu = qobject_cast<QMenu*>(each)) { add("menu", seenMenu(menu, menu->actionAt(menu->mapFromGlobal(where)))); }
		else if (auto* bar = qobject_cast<QMenuBar*>(each))
		{
			if (const QAction* title = bar->actionAt(bar->mapFromGlobal(where))) { add("menu", {{"menu", plainText(title->text())}}); }
		}
		else if (auto* clip = dynamic_cast<ClipView*>(each))
		{
			if (clip->getClip()) { add("clip", seenClip(clip->getClip())); }
		}
		else if (auto* control = dynamic_cast<AutomatableModel*>(model)) { add("control", steady(describeObject(control))); }
		else if (auto* track = dynamic_cast<Track*>(model))
		{
			add("track", {{"id", idOf(track)}, {"name", track->name()}});
		}
		else if (auto* effect = dynamic_cast<Effect*>(model))
		{
			add("effect", {{"id", idOf(effect)}, {"name", effect->displayName()}});
		}
		else if (auto* channel = dynamic_cast<MixerChannelView*>(each))
		{
			if (channel->channelIndex() < Engine::mixer()->numChannels())
			{
				add("mixer_channel", {{"index", channel->channelIndex()},
					{"name", Engine::mixer()->mixerChannel(channel->channelIndex())->m_name}});
			}
		}
		else if (auto* button = qobject_cast<QAbstractButton*>(each))
		{
			// A button of a toolbar is known by its action, any other by what it says of itself.
			const auto* tool = qobject_cast<QToolButton*>(button);
			const QString name = tool && tool->defaultAction() ? plainText(tool->defaultAction()->text())
				: !tip.isEmpty() ? tip : plainText(button->text());
			if (!name.isEmpty() && !seen.contains("tool")) { seen.insert("tool", name); }
		}
		if (auto* window = qobject_cast<QMdiSubWindow*>(each))
		{
			if (window->widget())
			{
				const QJsonObject inside = seenWindow(window->widget());
				for (auto member = inside.constBegin(); member != inside.constEnd(); ++member)
				{
					if (!seen.contains(member.key())) { seen.insert(member.key(), member.value()); }
				}
			}
			break;
		}
	}
	// The toolbar, the menu bar and the side bar are LMMS's own window's.
	if (!seen.contains("window")) { seen.insert("window", "main"); }
	if (!part.isEmpty()) { seen.insert("part", part); }
	// A tool tip says what a thing is where nothing else does. One with a number in it is a reading, as a
	// fader's level or the processor's load, and would make the same thing another one each time it changed.
	static const QRegularExpression digit("\\d");
	if (!tip.isEmpty() && tip != seen.value("tool").toString() && !seen.contains("control") && !tip.contains(digit))
	{
		seen.insert("tip", tip);
	}
	return seen;
}

QJsonObject aide::describeView()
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
	if (s_attention)
	{
		if (!s_attention->pointer().isEmpty()) { view.insert("pointer", s_attention->pointer()); }
		view.insert("attention", s_attention->recent());
	}
	return view;
}

void registerAideView(AideSurface& surface)
{
	// LMMS without its window shows nothing.
	if (!getGUI()) { return; }
	surface.addSensor("view",
		"What the user has in front of them, which the project does not say. `windows` are the open ones, the "
		"front one first: `song_editor`, `pattern_editor`, `piano_roll`, `automation_editor`, `mixer`, an "
		"`instrument` or `sample_track` with its `track`, and others by `title`. `cogent_chat` is the chat with "
		"you, so when the user has just written to you, what they were looking at is the window after it. Each "
		"editor that is open says what it shows: `song_editor` the `bars` in view and the `selected_clips`, "
		"`pattern_editor` its `pattern`, `piano_roll` its `clip` and the `selected_notes`, `automation_editor` "
		"its `clip`, and `mixer` the selected `channel`. An editor's `tools` are the ones the user has in hand, as "
		"draw or select, by the names on their buttons. Clips, tracks and channels have the ids the project "
		"gives them. `pointer` is what lies under the mouse pointer now, and `attention` the last few things the "
		"user `clicked`, `pointed_at` (rested the pointer on) or `opened` (a menu, with its `items`), the newest "
		"first; the chat window is left out of both, because the user goes there to write about what they looked "
		"at before. Each says what it is as far as LMMS knows: the `window` it is in, a `control`, `clip`, "
		"`track`, `effect` or `mixer_channel` with its id, a `tool` (a button, by its name), a `menu`, the kind "
		"of widget as `part`, and a tool tip that names it as `tip`. \"This clip\", \"what I selected\", \"this knob\", "
		"\"this menu\" or \"this tool\" in the chat means what is here: a selection if the words fit one, else "
		"the newest of `attention` that the words fit. The same reading comes with each chat message as its "
		"`context`, as it was when the user sent it. Pushed each time any of it changes, as often as four times "
		"a second.",
		AideSubscribe::state(250, [] { return QJsonValue(aide::describeView()); }));
	// LMMS has no signal for a selection, and its windows report in a dozen different ways. So the sensor is
	// said to have changed four times a second: while the cogent is subscribed the SDK reads it then, no more
	// often than the cogent asked, and pushes only a view that differs from the last.
	s_attention = new AideAttention(&surface);
	QObject::connect(s_attention, &QObject::destroyed, [] { s_attention = nullptr; });
	auto* timer = new QTimer(&surface);
	timer->setInterval(250);
	QObject::connect(timer, &QTimer::timeout, &surface, [&surface] {
		// While a project loads, its windows are between two states.
		if (Engine::getSong()->isLoadingProject()) { return; }
		s_attention->look();
		surface.aide()->sensorChanged("view");
	});
	timer->start();
	registerAidePointing(surface);
}

} // namespace lmms
