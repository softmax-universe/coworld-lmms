/*
 * AideChatView.h - the chat with the user's cogent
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

#ifndef LMMS_GUI_AIDE_CHAT_VIEW_H
#define LMMS_GUI_AIDE_CHAT_VIEW_H

#include <QString>
#include <QColor>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QTextBrowser;
class QUrl;

namespace softmax::aide
{
class Aide;
}

namespace lmms
{

class AideSurface;

namespace gui
{

//! A window in which the user writes to their cogent and reads its replies.
//! It draws the chat the AIDE SDK keeps: the thread's messages, what is not
//! sent yet, and what the cogent is doing.
class AideChatView : public QWidget
{
	Q_OBJECT
public:
	//! With `window` it is a window of its own in LMMS. Without, a panel for another window to hold.
	explicit AideChatView(AideSurface* surface, bool window = true);
	//! The colour this user and their cogent have, as in a session's chat: the user's messages are filled
	//! with it and the cogent's are framed in it. Without one, the theme's own colours.
	void setAccent(const QColor& accent);
	//! A person's message filled with their colour, or their cogent's framed in it: one row of a chat, as
	//! rich text. `mine` puts it on the right. `text` and `name` are plain text, `note` is rich text.
	static QString bubble(const QPalette& colors, const QColor& accent, bool cogent, bool mine,
		const QString& name, const QString& text, const QString& note = {});
	//! The colour of a member of a session, the same in every copy: `owner`, `guest1`, `guest2`...
	static QColor accentOf(const QString& member);

private:
	void draw();
	void drawStatus();
	void keepPlace();
	void send();
	void followLink(const QUrl& link);

	softmax::aide::Aide* m_aide;
	QTextBrowser* m_messages;
	QLineEdit* m_input;
	QLabel* m_status;
	QPushButton* m_stop;
	QColor m_accent;
	//! The thread as it was last drawn.
	QString m_drawn;
	//! Where the reader is in it: at the end, or at a place of their own.
	bool m_atEnd = true;
	int m_place = 0;
	//! While the bar is moved by this window and not by the reader.
	bool m_placing = false;
};

} // namespace gui

} // namespace lmms

#endif // LMMS_GUI_AIDE_CHAT_VIEW_H
