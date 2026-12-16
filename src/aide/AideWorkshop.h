/*
 * AideWorkshop.h - the cogent changes LMMS itself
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

#ifndef LMMS_AIDE_WORKSHOP_H
#define LMMS_AIDE_WORKSHOP_H

#include <QList>
#include <QString>
#include <QStringList>
#include <functional>
#include <optional>

#include "lmms_export.h"

namespace lmms
{

class AideSurface;

/*! Where and how a copy of LMMS that was built from source is changed.
 *
 *  The cogent sends a change to LMMS's own source as a patch. LMMS applies it
 *  to the checkout it was built from, builds, runs the tests, and commits what
 *  passes on a branch of that checkout. What is built waits there: LMMS goes
 *  on as it is until it is restarted, by the cogent or by the user.
 */
struct LMMS_EXPORT AideWorkshopSetup
{
	//! The git checkout this copy was built from.
	QString source;
	//! The git program.
	QString git;
	//! The program that builds the checkout, and its arguments.
	QStringList build;
	//! Programs that must each end with 0 before a change counts as built.
	QList<QStringList> tests;
	//! Leaves this copy of LMMS for the one that is built.
	std::function<void()> restart;
};

//! The workshop of this copy of LMMS: none for a copy that does not run from the folder it was built in, whose
//! source is not a git checkout, or with `LMMS_AIDE_WORKSHOP=0`.
LMMS_EXPORT std::optional<AideWorkshopSetup> aideWorkshopOfThisBuild();

//! Registers the `workshop` sensor and the `change_app` and `restart_app` actuators.
LMMS_EXPORT void registerAideWorkshop(AideSurface& surface, const AideWorkshopSetup& setup);

/*! Writes the project as it is, saved or not, into `folder`, with a note of
 *  the file it belongs to. Returns the note's path, or nothing when it could
 *  not be written. */
LMMS_EXPORT QString aideSaveForRestart(const QString& folder);

/*! Brings back the project a note names, as `aideSaveForRestart` left it:
 *  under its own file name, and unsaved if it was. The note and what it
 *  names are removed. False when there is no such note. */
LMMS_EXPORT bool aideResumeAfterRestart(const QString& note);

//! The environment variable that names the note to a copy of LMMS started by a restart.
inline constexpr const char* AideResumeVariable = "LMMS_AIDE_RESUME";

} // namespace lmms

#endif // LMMS_AIDE_WORKSHOP_H
