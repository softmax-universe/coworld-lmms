/*
 * AideSessionView.h - the window of the session: who is in it, and its chat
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

#ifndef LMMS_GUI_AIDE_SESSION_VIEW_H
#define LMMS_GUI_AIDE_SESSION_VIEW_H

#include <QJsonArray>
#include <QString>
#include <QWidget>

class QCheckBox;
class QLabel;
class QTabWidget;
class QLineEdit;
class QListWidget;
class QPushButton;
class QTextBrowser;
class QTimer;

namespace lmms
{

class AideSession;
class AideSurface;

namespace gui
{

class AideChatView;

//! A window in which the user makes the session public or private, finds
//! the public sessions on the relay and joins, forks or leaves one, and
//! reads and writes the session's chat. Beside that chat, on a tab of its
//! own, is the user's chat with their own cogent. Each person has a colour
//! in both, which their cogent shares. The owner of a session has a third
//! tab: the song's versions, to go back to one, and what the others changed
//! that waits for the owner to take it.
class AideSessionView : public QWidget
{
	Q_OBJECT
public:
	explicit AideSessionView(AideSession* session, AideSurface* surface);

private:
	void draw();
	void drawSessions();
	void drawVersions();
	void decide(bool takeIt);
	//! The code of the session chosen in the list, or the address or code the user types when none is.
	QString chosenOrAsked(const QString& what);
	void publishOrNot();
	void join();
	void fork();
	void send();
	//! Asks for a session's address. Empty when the user gave none.
	QString askAddress(const QString& what);

	AideSession* m_session;
	QLabel* m_status;
	QPushButton* m_publish;
	QPushButton* m_join;
	QPushButton* m_fork;
	QPushButton* m_leave;
	QLineEdit* m_name;
	QLineEdit* m_relay;
	QCheckBox* m_list;
	//! The public sessions on the relay, to choose one from. Shown while this copy is in none.
	QListWidget* m_sessions;
	QPushButton* m_refresh;
	QTimer* m_refreshing;
	//! The session's chat, and the user's with their cogent.
	QTabWidget* m_chats;
	AideChatView* m_cogent;
	QTextBrowser* m_messages;
	QLineEdit* m_input;
	//! The owner's tab.
	QWidget* m_history;
	QCheckBox* m_review;
	QListWidget* m_waiting;
	QPushButton* m_take;
	QPushButton* m_decline;
	QListWidget* m_versions;
	QPushButton* m_restore;
	AideSurface* m_surface;
	//! Why the last thing asked for did not work, until the next works.
	QString m_note;
	QString m_drawn;
	QJsonArray m_drawnVersions, m_drawnWaiting;
};

} // namespace gui

} // namespace lmms

#endif // LMMS_GUI_AIDE_SESSION_VIEW_H
