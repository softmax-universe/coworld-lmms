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

#include <QJsonArray>
#include <QJsonObject>

class QObject;

namespace lmms
{

class AutomatableModel;
class Clip;
class Effect;
class EffectChain;
class JournallingObject;
class Track;

/*! How much a description holds. Each level leaves out what the one before
 *  it left out, and one thing more. */
enum class AideDetail
{
	Everything = 0,
	NoNotes = 1,    //!< Clips say how many notes they hold, not which.
	NoControls = 2, //!< Instruments and effects are named, without their controls.
	Outline = 3     //!< Tracks and mixer channels only.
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
/*! Every control under `owner`, except those of the clips and effects
 *  under it, which are described with their clip or effect. */
QJsonArray describeControls(QObject* owner);

QJsonObject describeClip(Clip* clip, AideDetail detail);
QJsonObject describeEffect(Effect* effect, AideDetail detail);
QJsonArray describeEffects(EffectChain* chain, AideDetail detail);
QJsonObject describeTrack(Track* track, AideDetail detail);
QJsonArray describeMixer(AideDetail detail);
QJsonObject describeTransport();
QJsonObject describeProject(AideDetail detail);
//! The instruments, effects, samples and presets this copy of LMMS has.
QJsonObject describeLibrary();
//! Any journalling object, as much as says what it is: for the user's actions.
QJsonObject describeObject(JournallingObject* object);

} // namespace aide

} // namespace lmms

#endif // LMMS_AIDE_DESCRIBE_H
