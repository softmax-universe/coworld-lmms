/*
 * AideDescribe.h - the project as JSON, for the cogent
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

#ifndef LMMS_AIDE_DESCRIBE_H
#define LMMS_AIDE_DESCRIBE_H

#include "Plugin.h"
#include <QJsonArray>
#include <QJsonObject>

class QObject;
class QPoint;
class QWidget;

namespace lmms
{

class AutomatableModel;
class Clip;
class Effect;
class EffectChain;
class JournallingObject;
class Track;

/*! How much a description holds. Each level leaves out what the one before
 *  it left out, and one thing more. The `project` sensor pushes the outline,
 *  and a pull of it says which level it wants. */
enum class AideDetail
{
	Everything = 0,
	NoNotes = 1,    //!< Clips say how many notes they hold, not which.
	NoControls = 2, //!< Instruments and effects are named, without their controls.
	Outline = 3     //!< Tracks and mixer channels only.
};

//! A stretch of the song, in ticks from `begin` up to `end`: a description
//! given one holds only the clips, notes and automation points that lie in it.
struct AideRange
{
	bool whole = true;
	int begin = 0, end = 0;
};

namespace aide
{

//! The id everything is addressed by: its journalling id.
qint64 idOf(const JournallingObject* object);
//! The object with this id that is a T, or null.
JournallingObject* objectOf(const QJsonValue& id);

/*! One control: any value a knob, fader, switch or list in LMMS sets.
 *  `{id, name, value, min, max, step, type}`, with `options` for a list. */
QJsonObject describeControl(AutomatableModel* model, const QObject* owner = nullptr);
//! A value as a control takes it: within its range and on its step, as its knob puts it.
float onGrid(const AutomatableModel* model, float value);
/*! Every control under `owner`, except those of the clips and effects
 *  under it, which are described with their clip or effect. */
QJsonArray describeControls(QObject* owner);

QJsonObject describeClip(Clip* clip, AideDetail detail, const AideRange& range = {});
QJsonObject describeEffect(Effect* effect, AideDetail detail);
QJsonArray describeEffects(EffectChain* chain, AideDetail detail);
//! A track of the pattern editor is not in song time, so `range` leaves it whole.
QJsonObject describeTrack(Track* track, AideDetail detail, const AideRange& range = {});
QJsonObject describeMixerChannel(int index, AideDetail detail);
QJsonArray describeMixer(AideDetail detail);
QJsonObject describeTransport();
QJsonObject describeProject(AideDetail detail, const AideRange& range = {});

/*! Bars `[first, last]`, counted from 1 as LMMS shows them, as a range of
 *  ticks. False, with why in `error`, when `bars` is not two such numbers. */
bool rangeOfBars(const QJsonValue& bars, AideRange& range, QString& error);
/*! What a pull of the `project` sensor asks for: `{track}`, `{clip}` or
 *  `{mixer_channel}` for that one thing, else the whole project; `bars` for
 *  only what lies in them; `detail` for how much. Null, with why in `error`,
 *  when the arguments name nothing LMMS has. */
QJsonValue describeProjectPart(const QJsonObject& args, QString& error);
//! The instruments, effects, samples and presets this copy of LMMS has.
QJsonObject describeLibrary();
using EffectKey = Plugin::Descriptor::SubPluginFeatures::Key;
QList<EffectKey> effectKeys();
QString effectId(const EffectKey& key);
QJsonObject searchLibrary(const QString& kind, const QString& query, int offset, int limit);
//! Any journalling object, as much as says what it is: for the user's actions.
QJsonObject describeObject(JournallingObject* object);
/*! What the user has in front of them: the open windows, the front one
 *  first, and what each open editor shows and has selected. Empty without
 *  LMMS's window. In AideView.cpp. */
QJsonObject describeView();
/*! What a widget of LMMS's window is, with the window, track, effect or
 *  mixer channel it lies in: `window`, and what applies of `control`, `clip`,
 *  `track`, `effect`, `mixer_channel`, `tool`, `menu`, `part` and `tip`.
 *  `where` is the place on the screen that is meant, for a menu's item.
 *  Empty for the chat window. In AideView.cpp. */
QJsonObject describeWidget(QWidget* widget, const QPoint& where);
//! The window whose content `inside` is: its kind, its title, the track an instrument's window is of. In AideView.cpp.
QJsonObject describeWindow(QWidget* inside);
//! A button's or a menu item's name as the user reads it: without markup and without the mark of its key.
QString plainText(QString text);

} // namespace aide

} // namespace lmms

#endif // LMMS_AIDE_DESCRIBE_H
