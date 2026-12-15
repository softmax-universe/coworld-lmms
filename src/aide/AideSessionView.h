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

#include <QString>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QTextBrowser;

namespace lmms
{

class AideSession;

namespace gui
{

//! A window in which the user makes the session public or private, joins,
//! forks or leaves someone's, and reads and writes the session's chat.
class AideSessionView : public QWidget
{
	Q_OBJECT
public:
	explicit AideSessionView(AideSession* session);

private:
	void draw();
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
	QTextBrowser* m_messages;
	QLineEdit* m_input;
	//! Why the last thing asked for did not work, until the next works.
	QString m_note;
	QString m_drawn;
};

} // namespace gui

} // namespace lmms

#endif // LMMS_GUI_AIDE_SESSION_VIEW_H
