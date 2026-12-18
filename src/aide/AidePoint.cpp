/*
 * AidePoint.cpp - how the cogent shows the user something in LMMS's window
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

#include <functional>

#include <QAbstractButton>
#include <QAction>
#include <QApplication>
#include <QElapsedTimer>
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QPointer>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>

#include "AideChatView.h"
#include "AideDescribe.h"
#include "AideSurface.h"
#include "AudioBusHandle.h"
#include "AutomatableModel.h"
#include "AutomationClip.h"
#include "AutomationEditor.h"
#include "ClipView.h"
#include "ControllerRackView.h"
#include "Effect.h"
#include "EffectChain.h"
#include "EffectControls.h"
#include "EffectView.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "Instrument.h"
#include "InstrumentTrack.h"
#include "InstrumentTrackView.h"
#include "InstrumentTrackWindow.h"
#include "MainWindow.h"
#include "MicrotunerConfig.h"
#include "MidiClip.h"
#include "Mixer.h"
#include "MixerChannelView.h"
#include "MixerView.h"
#include "ModelView.h"
#include "NStateButton.h"
#include "PatternEditor.h"
#include "PatternStore.h"
#include "PianoRoll.h"
#include "ProjectNotes.h"
#include "SampleTrack.h"
#include "SampleTrackView.h"
#include "SampleTrackWindow.h"
#include "Song.h"
#include "SongEditor.h"
#include "TabWidget.h"
#include "TimeLineWidget.h"
#include "Timeline.h"
#include "TimePos.h"
#include "Track.h"
#include "TrackContainerView.h"
#include "TrackView.h"

namespace lmms
{

namespace
{

using namespace gui;

// The windows a cogent can name. An instrument's own window is named by its track.
const QStringList Windows{"song_editor", "pattern_editor", "piano_roll", "automation_editor", "mixer",
	"project_notes", "controller_rack", "microtuner", "cogent_chat", "main"};

/*! A mark drawn around something in LMMS's window, with a few words beside
 *  it: a ring that beats, so that the eye finds it.
 *
 *  It is a widget of the window the thing is in, laid over it, and takes no
 *  mouse or key: the user works through it. It follows what it marks, hides
 *  with it, and goes when its time is up.
 */
class AideMark : public QWidget
{
public:
	//! Marks `part` of `on`, in `on`'s own coordinates, or all of it without a part.
	AideMark(QWidget* on, std::function<QRect()> part, const QString& label, int ms) :
		QWidget(on->window()),
		m_on(on),
		m_part(std::move(part)),
		m_label(label),
		m_ms(ms)
	{
		// By which a test finds the marks.
		setObjectName("aide_mark");
		setAttribute(Qt::WA_TransparentForMouseEvents);
		setAttribute(Qt::WA_NoSystemBackground);
		setFocusPolicy(Qt::NoFocus);
		QFont bold = font();
		bold.setBold(true);
		setFont(bold);
		m_clock.start();
		m_timer.setInterval(FrameMs);
		connect(&m_timer, &QTimer::timeout, this, &AideMark::place);
		m_timer.start();
		place();
	}

	const QWidget* on() const { return m_on; }
	bool onScreen() const { return isVisible(); }

protected:
	void paintEvent(QPaintEvent*) override
	{
		QPainter painter(this);
		painter.setRenderHint(QPainter::Antialiasing);
		const QRectF ring = QRectF(m_ring).adjusted(1.5, 1.5, -1.5, -1.5);
		painter.setBrush(Qt::NoBrush);
		painter.setPen(QPen(Colour, 3));
		painter.drawRoundedRect(ring, Corner, Corner);
		// A second ring spreads from the first and fades, once a beat.
		const qreal beat = (m_clock.elapsed() % BeatMs) / qreal(BeatMs);
		QColor fading = Colour;
		fading.setAlphaF(1 - beat);
		painter.setPen(QPen(fading, 2));
		const qreal spread = beat * Spread;
		painter.drawRoundedRect(ring.adjusted(-spread, -spread, spread, spread), Corner + spread, Corner + spread);
		if (m_label.isEmpty()) { return; }
		painter.setPen(Qt::NoPen);
		painter.setBrush(Colour);
		painter.drawRoundedRect(m_bubble, Corner, Corner);
		painter.setPen(Ink);
		painter.drawText(m_bubble.adjusted(Pad, Pad / 2, -Pad, -Pad / 2), Qt::TextWordWrap | Qt::AlignLeft | Qt::AlignVCenter, m_label);
	}

private:
	static constexpr int FrameMs = 33, BeatMs = 1200;
	static constexpr int Margin = 4, Spread = 9, Corner = 6, Pad = 8, WidestLabel = 280;
	// Amber on LMMS's dark panels, which are green and grey.
	static inline const QColor Colour{255, 176, 0};
	static inline const QColor Ink{24, 24, 24};

	void place()
	{
		if (!m_on || m_clock.elapsed() > m_ms)
		{
			m_timer.stop();
			deleteLater();
			return;
		}
		// A window the user pulls out of LMMS's own takes its marks with it.
		QWidget* window = m_on->window();
		if (parentWidget() != window) { setParent(window); }
		const QRect part = m_part ? m_part() : m_on->rect();
		const QRect seen = m_on->visibleRegion().boundingRect() & part;
		if (!m_on->isVisible() || seen.isEmpty())
		{
			hide();
			return;
		}
		const QRect lies(m_on->mapTo(window, seen.topLeft()), seen.size());
		// Another window laid over what is marked hides the mark too. The window is asked what lies there for
		// the mouse, which the marks themselves never do.
		const QWidget* top = m_on == window ? m_on.data() : window->childAt(lies.center());
		if (top != m_on && !m_on->isAncestorOf(top))
		{
			hide();
			return;
		}
		const QRect ring = lies.adjusted(-Margin, -Margin, Margin, Margin);
		QRect all = ring.adjusted(-Spread - 2, -Spread - 2, Spread + 2, Spread + 2);
		QRect bubble;
		if (!m_label.isEmpty())
		{
			const QSize text = fontMetrics().boundingRect(QRect(0, 0, WidestLabel, 2000), Qt::TextWordWrap, m_label).size();
			bubble = QRect(0, 0, text.width() + 2 * Pad + 2, text.height() + Pad + 2);
			// Under what it marks, or over it where there is no room under, and inside the window.
			const int under = ring.bottom() + Spread + 4;
			bubble.moveTop(under + bubble.height() <= window->height() ? under : qMax(0, ring.top() - Spread - 4 - bubble.height()));
			bubble.moveLeft(qBound(0, ring.left(), qMax(0, window->width() - bubble.width())));
			all |= bubble;
		}
		setGeometry(all);
		m_ring = ring.translated(-all.topLeft());
		m_bubble = bubble.translated(-all.topLeft());
		show();
		if (window->children().constLast() != this) { raise(); }
		update();
	}

	QPointer<QWidget> m_on;
	std::function<QRect()> m_part;
	QString m_label;
	int m_ms;
	QRect m_ring, m_bubble;
	QElapsedTimer m_clock;
	QTimer m_timer;
};

//! Something in the window: the widget that draws it, and the part of the widget that is meant.
struct Place
{
	QPointer<QWidget> widget;
	std::function<QRect()> part;
};

QWidget* contentOf(const QString& window)
{
	GuiApplication* gui = getGUI();
	if (window == "song_editor") { return gui->songEditor(); }
	if (window == "pattern_editor") { return gui->patternEditor(); }
	if (window == "piano_roll") { return gui->pianoRoll(); }
	if (window == "automation_editor") { return gui->automationEditor(); }
	if (window == "mixer") { return gui->mixerView(); }
	if (window == "project_notes") { return gui->getProjectNotes(); }
	if (window == "controller_rack") { return gui->getControllerRackView(); }
	if (window == "microtuner") { return gui->getMicrotunerConfig(); }
	if (window == "cogent_chat") { return gui->getAideChatView(); }
	if (window == "main") { return gui->mainWindow(); }
	return nullptr;
}

// Opens every tab and window around a widget and brings its window to the front, so that it is on the screen.
void bringForward(QWidget* widget)
{
	MainWindow* main = getGUI()->mainWindow();
	for (QWidget* each = widget; each && each != main; each = each->parentWidget())
	{
		QWidget* around = each->parentWidget();
		if (auto* tabs = dynamic_cast<TabWidget*>(around))
		{
			// LMMS's own tabs do not say which of them holds a widget.
			for (int tab = 0; tab < 16 && each->isHidden(); ++tab) { tabs->setActiveTab(tab); }
		}
		if (auto* area = qobject_cast<QScrollArea*>(each))
		{
			if (area->widget() && area->widget()->isAncestorOf(widget)) { area->ensureWidgetVisible(widget); }
		}
		else if (each->isWindow())
		{
			// A window the user pulled out of LMMS's own: its frame there stays hidden.
			each->show();
			each->raise();
			each->activateWindow();
			break;
		}
		else if (auto* window = qobject_cast<QMdiSubWindow*>(each))
		{
			window->show();
			if (window->widget()) { window->widget()->show(); }
			main->workspace()->setActiveSubWindow(window);
		}
	}
}

// The widget that draws a model: one in the window in front before one elsewhere on the screen, and that
// before one that is not on it. A track's volume has a knob in its row and another in its instrument's window.
QWidget* widgetOf(const Model* model)
{
	const QMdiSubWindow* front = getGUI()->mainWindow()->workspace()->activeSubWindow();
	QWidget* shown = nullptr;
	QWidget* hidden = nullptr;
	for (QWidget* each : QApplication::allWidgets())
	{
		const auto* view = dynamic_cast<ModelView*>(each);
		if (!view || view->model() != model) { continue; }
		if (!each->isVisible()) { hidden = each; }
		else if (front && front->isAncestorOf(each)) { return each; }
		else if (!shown) { shown = each; }
	}
	return shown ? shown : hidden;
}

template<class View, class Of> View* viewOf(const Of* of, Of* (View::*get)())
{
	View* hidden = nullptr;
	for (View* each : getGUI()->mainWindow()->findChildren<View*>())
	{
		if ((each->*get)() != of) { continue; }
		if (each->isVisible()) { return each; }
		hidden = each;
	}
	return hidden;
}

TrackView* rowOf(const Track* track) { return viewOf<TrackView, Track>(track, &TrackView::getTrack); }
ClipView* boxOf(const Clip* clip) { return viewOf<ClipView, Clip>(clip, &ClipView::getClip); }
EffectView* rackOf(const Effect* effect) { return viewOf<EffectView, Effect>(effect, &EffectView::effect); }

// An instrument's or a sample track's own window, opened. Null for a track that has none.
QWidget* openWindowOf(Track* track)
{
	TrackView* row = rowOf(track);
	if (auto* instrument = dynamic_cast<InstrumentTrackView*>(row))
	{
		InstrumentTrackWindow* window = instrument->getInstrumentTrackWindow();
		window->toggleVisibility(true);
		return window;
	}
	if (auto* sample = dynamic_cast<SampleTrackView*>(row))
	{
		SampleTrackWindow* window = sample->getSampleTrackWindow();
		window->toggleVisibility(true);
		return window;
	}
	return nullptr;
}

// An effect in its rack: the mixer's, with its channel chosen, or the one in its track's window.
EffectView* shownInRack(Effect* effect)
{
	Mixer* mixer = Engine::mixer();
	for (int index = 0; index < mixer->numChannels(); ++index)
	{
		if (&mixer->mixerChannel(index)->m_fxChain == effect->effectChain())
		{
			getGUI()->mixerView()->setCurrentMixerChannel(index);
			return rackOf(effect);
		}
	}
	for (const TrackContainer* tracks : {static_cast<TrackContainer*>(Engine::getSong()), static_cast<TrackContainer*>(Engine::patternStore())})
	{
		for (Track* track : tracks->tracks())
		{
			auto* instrument = dynamic_cast<InstrumentTrack*>(track);
			auto* sample = dynamic_cast<SampleTrack*>(track);
			AudioBusHandle* bus = instrument ? instrument->audioBusHandle() : sample ? sample->audioBusHandle() : nullptr;
			if (bus && bus->effects() == effect->effectChain()) { openWindowOf(track); }
		}
	}
	return rackOf(effect);
}

// An effect's own window of controls, opened.
QWidget* openControlsOf(Effect* effect)
{
	EffectView* rack = shownInRack(effect);
	QWidget* controls = widgetOf(effect->controls());
	if (rack && controls && !controls->isVisible()) { rack->editControls(); }
	return controls;
}

// The knob, fader, switch or list that sets a control, with the window it is in opened if it was not.
QWidget* knobOf(AutomatableModel* control)
{
	QWidget* knob = widgetOf(control);
	if (knob && knob->isVisible()) { return knob; }
	// It is in a window that is closed or not made yet, or in a rack that another has taken the place of: the
	// one of the effect or the track it belongs to.
	for (QObject* each = control->parent(); each; each = each->parent())
	{
		if (auto* effect = dynamic_cast<Effect*>(each))
		{
			// An effect's switch, mix, decay and gate are in its rack, and the rest in its own window.
			EffectView* rack = shownInRack(effect);
			if (!rack || !knob || !rack->isAncestorOf(knob)) { openControlsOf(effect); }
			break;
		}
		if (auto* track = dynamic_cast<Track*>(each))
		{
			openWindowOf(track);
			return widgetOf(control);
		}
	}
	// An instrument's own knob, as a TripleOscillator's wave shape: the instrument is not a child of its track,
	// so the track whose instrument holds the control is looked for, and its window opened.
	for (const TrackContainer* tracks : {static_cast<TrackContainer*>(Engine::getSong()), static_cast<TrackContainer*>(Engine::patternStore())})
	{
		for (Track* track : tracks->tracks())
		{
			auto* instrumentTrack = dynamic_cast<InstrumentTrack*>(track);
			const QObject* instrument = instrumentTrack ? instrumentTrack->instrument() : nullptr;
			if (!instrument) { continue; }
			for (const QObject* each = control; each; each = each->parent())
			{
				if (each == instrument)
				{
					openWindowOf(track);
					return widgetOf(control);
				}
			}
		}
	}
	return widgetOf(control);
}

// The parts of an editor's timeline that `point_at` can mark by `part`.
const QStringList TimelineParts{"timeline", "loop", "loop_start", "loop_end", "playhead"};

TimeLineWidget* timeLineOf(QWidget* window)
{
	if (!window) { return nullptr; }
	const QList<TimeLineWidget*> lines = window->findChildren<TimeLineWidget*>();
	return lines.isEmpty() ? nullptr : lines.first();
}

// Where a part of a timeline is drawn, in the timeline's own coordinates, kept inside what it shows.
QRect timelinePart(TimeLineWidget* line, const QString& part)
{
	const QRect all = line->rect();
	if (part == "timeline") { return all; }
	Timeline* timeline = line->timeline();
	auto at = [&](const TimePos& position, int half) {
		const int x = qBound(0, line->markerX(position), qMax(0, all.width() - 1));
		return QRect(x - half, 0, 2 * half, all.height()).intersected(all);
	};
	if (part == "loop_start") { return at(timeline->loopBegin(), 8); }
	if (part == "loop_end") { return at(timeline->loopEnd(), 8); }
	if (part == "playhead") { return at(timeline->pos(), 8); }
	const int begin = qBound(0, line->markerX(timeline->loopBegin()), qMax(0, all.width() - 1));
	const int end = qBound(0, line->markerX(timeline->loopEnd()), qMax(0, all.width() - 1));
	return QRect(begin, 0, qMax(16, end - begin), all.height()).intersected(all);
}

// The loop of a timeline, and where its playhead is, in ticks and in bars counted from 1.
QJsonObject describeTimeline(TimeLineWidget* line)
{
	Timeline* timeline = line->timeline();
	const double perBar = TimePos::ticksPerBar();
	return QJsonObject{
		{"parts", QJsonArray::fromStringList(TimelineParts)},
		{"loop", QJsonObject{{"enabled", timeline->loopEnabled()},
			{"start", timeline->loopBegin().getTicks()}, {"end", timeline->loopEnd().getTicks()},
			{"start_bar", timeline->loopBegin().getTicks() / perBar + 1}, {"end_bar", timeline->loopEnd().getTicks() / perBar + 1}}},
		{"playhead", timeline->ticks()},
	};
}

// Brings a clip of the song under the song editor's eye.
void scrollTo(ClipView* box)
{
	auto* editor = getGUI()->songEditor()->m_editor;
	if (!editor->isAncestorOf(box)) { return; }
	const int perBar = TimePos::ticksPerBar();
	const int first = editor->currentPosition().getTicks();
	const float across = qMax(0, editor->width() - editor->trackHeadWidth());
	const int last = first + static_cast<int>(across / qMax(1.f, editor->pixelsPerBar()) * perBar);
	const int start = box->getClip()->startPosition().getTicks();
	if (start >= first && start < last) { return; }
	for (QScrollBar* bar : editor->findChildren<QScrollBar*>(Qt::FindDirectChildrenOnly))
	{
		if (bar->orientation() == Qt::Horizontal) { bar->setValue(start / perBar * perBar); }
	}
}

//! A button or a box of a toolbar, by the name the user reads on it.
struct Tool
{
	QString name;
	QPointer<QWidget> widget;
};

// The tools of an editor's toolbars, or of LMMS's own toolbar for its main window.
QList<Tool> toolsOf(QWidget* window)
{
	QList<Tool> tools;
	MainWindow* main = getGUI()->mainWindow();
	if (window == main)
	{
		for (QAbstractButton* button : main->toolBar()->findChildren<QAbstractButton*>())
		{
			const QString name = aide::plainText(button->toolTip());
			if (!name.isEmpty() && !dynamic_cast<ModelView*>(button)) { tools.append({name, button}); }
		}
		return tools;
	}
	for (QToolBar* bar : window->findChildren<QToolBar*>())
	{
		for (QAction* action : bar->actions())
		{
			QWidget* widget = bar->widgetForAction(action);
			if (!widget || action->isSeparator()) { continue; }
			// A button is named by its action. A box an editor put there itself, as the zoom is, by its tool tip,
			// and so is a button added as a widget, as the timeline's loop points switch is: its action has no text.
			QString name = aide::plainText(qobject_cast<QToolButton*>(widget) ? action->text() : widget->toolTip());
			if (name.isEmpty()) { name = aide::plainText(widget->toolTip()); }
			if (!name.isEmpty()) { tools.append({name, widget}); }
		}
	}
	return tools;
}

// The tool whose name is `name`, or begins with it, or holds it.
QWidget* toolNamed(QWidget* window, const QString& name)
{
	const QList<Tool> tools = toolsOf(window);
	for (const auto& match : {std::function<bool(const QString&)>([&](const QString& each) { return each.compare(name, Qt::CaseInsensitive) == 0; }),
		std::function<bool(const QString&)>([&](const QString& each) { return each.startsWith(name, Qt::CaseInsensitive); }),
		std::function<bool(const QString&)>([&](const QString& each) { return each.contains(name, Qt::CaseInsensitive); })})
	{
		for (const Tool& tool : tools)
		{
			if (match(tool.name)) { return tool.widget; }
		}
	}
	return nullptr;
}

QJsonObject describeTools(const QString& name, QWidget* window)
{
	QJsonArray tools;
	for (const Tool& tool : toolsOf(window))
	{
		QJsonObject described{{"tool", tool.name}};
		const auto* button = qobject_cast<QAbstractButton*>(tool.widget);
		if (button && button->isCheckable()) { described.insert("chosen", button->isChecked()); }
		// A button that steps through states, as the loop points switch (0 off, 1 on) does, says which it is in.
		if (const auto* states = qobject_cast<const NStateButton*>(tool.widget)) { described.insert("state", states->state()); }
		tools.append(described);
	}
	QJsonObject described{{"window", name}, {"tools", tools}};
	if (window != getGUI()->mainWindow()) { described.insert("open", window->isVisible()); }
	if (window != getGUI()->mainWindow())
	{
		if (TimeLineWidget* line = timeLineOf(window)) { described.insert("timeline", describeTimeline(line)); }
	}
	return described;
}

QJsonArray describeMenus()
{
	QJsonArray menus;
	for (const QAction* title : getGUI()->mainWindow()->menuBar()->actions())
	{
		if (!title->menu()) { continue; }
		QJsonArray items;
		for (const QAction* item : title->menu()->actions())
		{
			if (item->isSeparator() || !item->isVisible()) { continue; }
			// View uses a tab-delimited shortcut in the label instead of QAction::shortcut.
			const QString label = item->text();
			QJsonObject described{{"item", aide::plainText(label.section('\t', 0, 0))}, {"enabled", item->isEnabled()}};
			if (item->isCheckable()) { described.insert("checked", item->isChecked()); }
			if (!item->statusTip().isEmpty()) { described.insert("tip", item->statusTip()); }
			const auto keys = item->shortcut().isEmpty() ? label.section('\t', 1) : item->shortcut().toString();
			if (!keys.isEmpty()) { described.insert("keys", keys); }
			if (item->menu())
			{
				QJsonArray under;
				for (const QAction* each : item->menu()->actions())
				{
					if (!each->isSeparator() && under.size() < 40) { under.append(aide::plainText(each->text())); }
				}
				described.insert("items", under);
			}
			items.append(described);
		}
		menus.append(QJsonObject{{"menu", aide::plainText(title->text())}, {"items", items}});
	}
	return menus;
}

/*! Finds what a cogent names and puts it on the screen. `own` asks for the
 *  thing's own window where it has one (a track's instrument, a clip's
 *  editor, an effect's controls); without it, for the thing where it lies
 *  among the others (a track's row, a clip's box, an effect in its rack).
 *  Leaves `error` set and the place empty when the name names nothing.
 */
Place find(const QJsonObject& args, bool own, AideResult& error)
{
	GuiApplication* gui = getGUI();
	// A tool is named with the window it is in, or alone for LMMS's own toolbar.
	const int named = args.contains("id") + args.contains("mixer_channel") + args.contains("menu")
		+ (args.contains("window") || args.contains("tool") || args.contains("part"));
	if (named != 1 || (args.contains("tool") && args.contains("part")))
	{
		error = aideInvalid("Name one thing: `id` (a control, track, clip or effect), `mixer_channel`, `window`, "
			"`window` with `tool`, `window` with `part`, or `menu`.");
		return {};
	}
	if (args.contains("id"))
	{
		JournallingObject* object = aide::objectOf(args.value("id"));
		QWidget* widget = nullptr;
		if (auto* control = dynamic_cast<AutomatableModel*>(object)) { widget = knobOf(control); }
		else if (auto* track = dynamic_cast<Track*>(object))
		{
			widget = own ? openWindowOf(track) : nullptr;
			if (!widget)
			{
				TrackView* row = rowOf(track);
				if (row) { row->trackContainerView()->scrollToTrackView(row); }
				widget = row;
			}
		}
		else if (auto* clip = dynamic_cast<Clip*>(object))
		{
			auto* notes = dynamic_cast<MidiClip*>(clip);
			auto* automation = dynamic_cast<AutomationClip*>(clip);
			if (own && notes)
			{
				gui->pianoRoll()->setCurrentMidiClip(notes);
				widget = gui->pianoRoll();
			}
			else if (own && automation)
			{
				gui->automationEditor()->open(automation);
				widget = gui->automationEditor();
			}
			else if (ClipView* box = boxOf(clip))
			{
				scrollTo(box);
				widget = box;
			}
		}
		else if (auto* effect = dynamic_cast<Effect*>(object))
		{
			widget = own ? openControlsOf(effect) : nullptr;
			if (!widget) { widget = shownInRack(effect); }
		}
		else
		{
			error = aideInvalid("`id` must be the id of a control, a track, a clip or an effect in the project as the "
				"`project` sensor last reported it.");
			return {};
		}
		if (!widget) { error = aideFailed("LMMS has no window that draws that."); }
		return {widget, {}};
	}
	if (args.contains("mixer_channel"))
	{
		const int index = args.value("mixer_channel").toInt(-1);
		if (index < 0 || index >= Engine::mixer()->numChannels())
		{
			error = aideInvalid(QString("The mixer has channels 0 to %1.").arg(Engine::mixer()->numChannels() - 1));
			return {};
		}
		if (own) { gui->mixerView()->setCurrentMixerChannel(index); }
		return {gui->mixerView()->channelView(index), {}};
	}
	if (args.contains("menu"))
	{
		// "Edit > Undo": the menu is what can be marked, and the rest is for the words beside the mark.
		const QString title = args.value("menu").toString().section('>', 0, 0).trimmed();
		QMenuBar* bar = gui->mainWindow()->menuBar();
		for (QAction* each : bar->actions())
		{
			if (aide::plainText(each->text()).compare(title, Qt::CaseInsensitive) != 0) { continue; }
			if (bar->isNativeMenuBar())
			{
				error = aideFailed("On this system LMMS's menus are in the system's menu bar, outside LMMS's "
					"window, where LMMS cannot draw. Tell the user the way in words, as \"Edit > Undo\".");
				return {};
			}
			return {bar, [bar = QPointer<QMenuBar>(bar), each = QPointer<QAction>(each)] {
				return bar && each ? bar->actionGeometry(each) : QRect();
			}};
		}
		error = aideInvalid("`menu` must begin with the name of one of LMMS's menus, as the `interface` sensor lists them.");
		return {};
	}
	const QString name = args.value("window").toString(args.contains("tool") ? "main" : args.contains("part") ? "song_editor" : "");
	QWidget* window = contentOf(name);
	if (!window)
	{
		error = aideInvalid(QString("`window` is one of %1. An instrument's own window is named by its track's `id`.").arg(Windows.join(", ")));
		return {};
	}
	if (args.contains("part"))
	{
		const QString part = args.value("part").toString();
		TimeLineWidget* line = timeLineOf(window);
		if (!line)
		{
			error = aideInvalid("Only the song editor, the piano roll and the automation editor have a timeline with parts.");
			return {};
		}
		if (!TimelineParts.contains(part))
		{
			error = aideInvalid(QString("`part` is one of %1.").arg(TimelineParts.join(", ")));
			return {};
		}
		return {line, [line = QPointer<TimeLineWidget>(line), part] { return line ? timelinePart(line, part) : QRect(); }};
	}
	if (!args.contains("tool"))
	{
		// A window is marked around its frame, and LMMS's own window around its workspace.
		if (window == gui->mainWindow()) { return {gui->mainWindow()->workspace(), {}}; }
		// One the user pulled out of LMMS's own is a window itself, and its frame there is hidden.
		return {window->isWindow() || !window->parentWidget() ? window : window->parentWidget(), {}};
	}
	const QString wanted = args.value("tool").toString().trimmed();
	QWidget* tool = wanted.isEmpty() ? nullptr : toolNamed(window, wanted);
	if (!tool)
	{
		error = aideInvalid(QString("The window `%1` has no tool of that name. The `interface` sensor lists the tools of each window.").arg(name));
	}
	return {tool, {}};
}

QJsonObject target(const char* what)
{
	return {
		{"id", QJsonObject{{"type", "integer"}, {"optional", true},
			{"description", QString("The id of a control, a track, a clip or an effect to %1.").arg(what)}}},
		{"mixer_channel", QJsonObject{{"type", "integer"}, {"minimum", 0}, {"optional", true},
			{"description", QString("The index of a mixer channel to %1, 0 for the master.").arg(what)}}},
		{"window", QJsonObject{{"type", "string"}, {"enum", QJsonArray::fromStringList(Windows)}, {"optional", true},
			{"description", QString("A window to %1. `main` is LMMS's own window, with its toolbar.").arg(what)}}},
	};
}

// What a place is, as the `view` sensor would say it of the same widget under the pointer.
QJsonObject seenAt(const Place& place)
{
	const QRect part = place.part ? place.part() : place.widget->rect();
	QJsonObject seen = aide::describeWidget(place.widget, place.widget->mapToGlobal(part.center()));
	// The chat window is left out of what the user looks at, and is still a window to bring forward.
	if (seen.isEmpty()) { seen = aide::describeWindow(getGUI()->getAideChatView()); }
	return seen;
}

/*! The marks on the screen. */
class AidePointing : public QObject
{
public:
	using QObject::QObject;

	AideResult show(const QJsonObject& args)
	{
		AideResult error;
		const Place place = find(args, true, error);
		if (!place.widget) { return error; }
		bringForward(place.widget);
		return AideResult(QJsonObject{{"showing", seenAt(place)}});
	}

	AideResult point(const QJsonObject& args)
	{
		const double seconds = args.value("seconds").toDouble(DefaultSeconds);
		if (!(seconds >= 1 && seconds <= MostSeconds))
		{
			return aideInvalid(QString("`seconds` is how long the mark stays, from 1 to %1.").arg(MostSeconds));
		}
		const QString label = args.value("label").toString();
		if (label.size() > MostLabel) { return aideInvalid(QString("`label` is at most %1 characters: a few words.").arg(MostLabel)); }
		AideResult error;
		const Place place = find(args, false, error);
		if (!place.widget) { return error; }
		bringForward(place.widget);
		// One thing at a time, unless the cogent says these belong together.
		const bool alone = !args.value("with_the_others").toBool();
		for (const auto& mark : std::as_const(m_marks))
		{
			if (mark && (alone || mark->on() == place.widget)) { delete mark.data(); }
		}
		m_marks.removeAll(nullptr);
		if (m_marks.size() >= MostMarks) { return aideBusy(QString("%1 marks are on the screen already. Take them away with `stop_pointing`.").arg(MostMarks)); }
		auto* mark = new AideMark(place.widget, place.part, label, static_cast<int>(seconds * 1000));
		m_marks.append(mark);
		return AideResult(QJsonObject{{"pointing_at", seenAt(place)}, {"seconds", seconds}, {"on_screen", mark->onScreen()}});
	}

	AideResult stop()
	{
		int gone = 0;
		for (const auto& mark : std::as_const(m_marks))
		{
			if (mark)
			{
				delete mark.data();
				++gone;
			}
		}
		m_marks.clear();
		return AideResult(QJsonObject{{"removed", gone}});
	}

private:
	static constexpr double DefaultSeconds = 8, MostSeconds = 120;
	static constexpr int MostMarks = 8, MostLabel = 200;

	QList<QPointer<AideMark>> m_marks;
};

} // namespace

void registerAidePointing(AideSurface& surface)
{
	auto* pointing = new AidePointing(&surface);

	QJsonObject shown = target("show");
	surface.addActuator("show",
		"Puts something in front of the user: brings a window to the front, opening it if it is closed. A track's "
		"`id` opens its instrument's own window, a clip's opens it in the piano roll or the automation editor, an "
		"effect's opens its controls, and a control's opens the window and the tab its knob is on. A "
		"`mixer_channel` is chosen in the mixer. It takes nothing from the user's hands: no selection changes, "
		"and nothing in the project. Use it before you explain something, so that the user sees what you mean. "
		"Name one thing.",
		shown, [pointing](const QJsonObject& args) { return pointing->show(args); });

	QJsonObject pointed = target("mark");
	pointed.insert("tool", QJsonObject{{"type", "string"}, {"optional", true},
		{"description", "A button or box of a window's toolbar, by its name or the start of it, as the `interface` "
			"sensor lists them: `{\"window\": \"piano_roll\", \"tool\": \"Draw mode\"}`. Without `window`, a tool of "
			"LMMS's own toolbar."}});
	pointed.insert("menu", QJsonObject{{"type", "string"}, {"optional", true},
		{"description", "One of LMMS's menus, as `Edit`, or the way to an item in it, as `Edit > Undo`: the menu's "
			"name in the menu bar is marked."}});
	pointed.insert("part", QJsonObject{{"type", "string"}, {"enum", QJsonArray::fromStringList(TimelineParts)}, {"optional", true},
		{"description", "A part of the timeline at the top of `window` (the song editor without it, or the piano roll "
			"or the automation editor): `timeline` the bar ruler, `loop` the loop between its markers, `loop_start` and "
			"`loop_end` its two markers, `playhead` where playback is. The `interface` sensor says where the loop is "
			"and whether it is on."}});
	pointed.insert("label", QJsonObject{{"type", "string"}, {"maxLength", 200}, {"optional", true},
		{"description", "A few words drawn beside the mark, as \"Cutoff: how bright the sound is\"."}});
	pointed.insert("seconds", QJsonObject{{"type", "number"}, {"minimum", 1}, {"maximum", 120}, {"optional", true},
		{"description", "How long the mark stays, 8 without it."}});
	pointed.insert("with_the_others", QJsonObject{{"type", "boolean"}, {"optional", true},
		{"description", "Keep the marks already on the screen, to show several things at once. Without it this "
			"mark replaces them."}});
	surface.addActuator("point_at",
		"Points at something in LMMS's window for the user: draws a beating ring around it, with a `label` beside "
		"it if you give one, for `seconds`. This is how you say \"this knob\" or \"here\". It can mark a control's "
		"knob or fader (an instrument's own knobs too), a track's row, a clip, an effect in its rack, a mixer "
		"channel, a window, a tool of a toolbar, a part of an editor's timeline (its loop markers, its playhead), "
		"or a menu. What is not on the screen is brought there first, as `show` does, but a track and a "
		"clip are marked where they lie in the song, and an effect in its rack. The user works on through the "
		"mark: it takes no click. The answer says what was marked and whether it is `on_screen`. Name one thing.",
		pointed, [pointing](const QJsonObject& args) { return pointing->point(args); });

	surface.addActuator("stop_pointing", "Takes every mark of `point_at` off the screen.", {},
		[pointing](const QJsonObject&) { return pointing->stop(); });

	surface.addSensor("interface",
		"What LMMS's window is made of besides the project: the tools of each window's toolbar, by the names on "
		"them, with which are `chosen`, and LMMS's menus with shortcuts, enabled states and checked toggles. These are the names `point_at` "
		"takes for a `tool` and a `menu`, and what the `view` sensor calls a tool the user has in hand. An editor "
		"with a timeline also has `timeline`: the `parts` `point_at` marks there, its `loop` (on or off, and from "
		"where to where, in ticks and in bars counted from 1) and its `playhead` in ticks. Pull it "
		"when the user asks where something is or what a tool does.",
		{},
		{{"window", QJsonObject{{"type", "string"}, {"enum", QJsonArray::fromStringList(Windows)}, {"optional", true},
			{"description", "Only this window's tools."}}}},
		[](const QJsonObject& args, AideReply reply) {
			if (args.contains("window"))
			{
				const QString name = args.value("window").toString();
				QWidget* window = contentOf(name);
				reply(window ? AideResult(describeTools(name, window))
					: aideInvalid(QString("`window` is one of %1.").arg(Windows.join(", "))));
				return;
			}
			QJsonArray windows;
			for (const QString& name : Windows) { windows.append(describeTools(name, contentOf(name))); }
			reply(AideResult(QJsonObject{{"windows", windows}, {"menus", describeMenus()}}));
		});
}

} // namespace lmms
