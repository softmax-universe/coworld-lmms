/*
 * AideSessionRelay.h - where sessions are listed, and a way to one that needs no open port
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

#ifndef LMMS_AIDE_SESSION_RELAY_H
#define LMMS_AIDE_SESSION_RELAY_H

#include <QHash>
#include <QHostAddress>
#include <QJsonObject>
#include <QObject>

#include "lmms_export.h"

class QWebSocket;
class QWebSocketServer;

namespace lmms
{

/*! A place where public sessions are listed and reached.
 *
 *  An owner's LMMS connects out to it and hosts a room, which gets a code of
 *  six letters and digits. The relay lists the rooms their owners made
 *  public, and whoever knows a room's code enters it: the relay then carries
 *  frames between that guest and the owner, so the owner's machine needs no
 *  port that others can reach. It reads nothing of what it carries, keeps no
 *  song, and forgets a room when its owner's socket closes.
 *
 *  doc/aide-session.md has the frames. `tests/LmmsSessionRelay` runs one.
 */
class LMMS_EXPORT AideSessionRelay : public QObject
{
	Q_OBJECT
public:
	explicit AideSessionRelay(QObject* parent = nullptr);
	//! Listens. With port 0, on any free port. False when it could not.
	bool listen(const QHostAddress& address, quint16 port);
	quint16 port() const;
	int rooms() const { return static_cast<int>(m_rooms.size()); }

private:
	struct Room
	{
		QWebSocket* owner = nullptr;
		QString title, ownerName;
		bool listed = false;
		int members = 1;
		QHash<QString, QWebSocket*> guests; // By the name the relay gave each.
		int guestCount = 0;
	};

	void received(QWebSocket* socket, const QJsonObject& frame);
	void closed(QWebSocket* socket);

	QWebSocketServer* m_server;
	QHash<QString, Room> m_rooms;
	//! The room a socket owns, and the room and name of a socket that entered one.
	QHash<QWebSocket*, QString> m_owners;
	QHash<QWebSocket*, QPair<QString, QString>> m_guests;
};

} // namespace lmms

#endif // LMMS_AIDE_SESSION_RELAY_H
