/*
 * AideSessionRelay.cpp - where sessions are listed, and a way to one that needs no open port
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

#include "AideSessionRelay.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QWebSocket>
#include <QWebSocketServer>

namespace lmms
{

namespace
{

constexpr int RoomsListed = 64;
constexpr int RoomsKept = 4096;

void sendTo(QWebSocket* socket, const QJsonObject& frame)
{
	if (socket) { socket->sendTextMessage(QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact))); }
}

// Six of the letters and digits that are not taken for one another when read aloud or typed.
QString newCode()
{
	static const char letters[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
	QString code;
	for (int index = 0; index < 6; ++index) { code += letters[QRandomGenerator::system()->bounded(32)]; }
	return code;
}

} // namespace

AideSessionRelay::AideSessionRelay(QObject* parent) :
	QObject(parent),
	m_server(new QWebSocketServer("lmms-session-relay", QWebSocketServer::NonSecureMode, this))
{
	connect(m_server, &QWebSocketServer::newConnection, this, [this] {
		while (QWebSocket* socket = m_server->nextPendingConnection())
		{
			socket->setParent(this);
			connect(socket, &QWebSocket::textMessageReceived, this, [this, socket](const QString& text) {
				received(socket, QJsonDocument::fromJson(text.toUtf8()).object());
			});
			connect(socket, &QWebSocket::disconnected, this, [this, socket] {
				closed(socket);
				socket->deleteLater();
			});
		}
	});
}

bool AideSessionRelay::listen(const QHostAddress& address, quint16 port)
{
	return m_server->listen(address, port);
}

quint16 AideSessionRelay::port() const
{
	return m_server->serverPort();
}

void AideSessionRelay::received(QWebSocket* socket, const QJsonObject& frame)
{
	const QString type = frame.value("type").toString();
	// A guest in a room: all it sends is for the owner.
	if (const auto guest = m_guests.constFind(socket); guest != m_guests.constEnd())
	{
		sendTo(m_rooms.value(guest->first).owner, {{"type", "from"}, {"peer", guest->second}, {"frame", frame}});
		return;
	}
	// An owner: frames for one guest, and what the list says of the room.
	if (const auto owned = m_owners.constFind(socket); owned != m_owners.constEnd())
	{
		Room& room = m_rooms[*owned];
		if (type == "to") { sendTo(room.guests.value(frame.value("peer").toString()), frame.value("frame").toObject()); }
		else if (type == "drop")
		{
			if (QWebSocket* guest = room.guests.value(frame.value("peer").toString())) { guest->close(); }
		}
		else if (type == "update")
		{
			room.members = frame.value("members").toInt(room.members);
			room.listed = frame.value("public").toBool(room.listed);
		}
		return;
	}
	if (type == "list")
	{
		QJsonArray sessions;
		for (auto room = m_rooms.constBegin(); room != m_rooms.constEnd() && sessions.size() < RoomsListed; ++room)
		{
			if (!room->listed) { continue; }
			sessions.append(QJsonObject{{"code", room.key()}, {"title", room->title}, {"owner", room->ownerName},
				{"members", room->members}});
		}
		sendTo(socket, {{"type", "sessions"}, {"sessions", sessions}});
	}
	else if (type == "host")
	{
		if (m_rooms.size() >= RoomsKept) { return sendTo(socket, {{"type", "refused"}, {"why", "The relay is full."}}); }
		QString code = newCode();
		while (m_rooms.contains(code)) { code = newCode(); }
		Room room;
		room.owner = socket;
		room.title = frame.value("title").toString().left(64);
		room.ownerName = frame.value("owner").toString().left(64);
		room.listed = frame.value("public").toBool();
		m_rooms.insert(code, room);
		m_owners.insert(socket, code);
		sendTo(socket, {{"type", "hosted"}, {"code", code}});
	}
	else if (type == "enter")
	{
		const QString code = frame.value("code").toString().toUpper();
		const auto room = m_rooms.find(code);
		if (room == m_rooms.end()) { return sendTo(socket, {{"type", "no_session"}}); }
		const QString peer = QString::number(++room->guestCount);
		room->guests.insert(peer, socket);
		m_guests.insert(socket, {code, peer});
		sendTo(socket, {{"type", "entered"}});
	}
}

void AideSessionRelay::closed(QWebSocket* socket)
{
	if (const auto guest = m_guests.constFind(socket); guest != m_guests.constEnd())
	{
		const auto room = m_rooms.find(guest->first);
		if (room != m_rooms.end())
		{
			room->guests.remove(guest->second);
			sendTo(room->owner, {{"type", "peer_left"}, {"peer", guest->second}});
		}
		m_guests.erase(guest);
		return;
	}
	const auto owned = m_owners.constFind(socket);
	if (owned == m_owners.constEnd()) { return; }
	// The room goes with its owner, and its guests are let go.
	const Room room = m_rooms.take(*owned);
	m_owners.erase(owned);
	for (QWebSocket* guest : room.guests)
	{
		m_guests.remove(guest);
		guest->close();
	}
}

} // namespace lmms
