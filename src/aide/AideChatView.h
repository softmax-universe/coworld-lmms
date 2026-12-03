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

#include <QWidget>

class QLabel;
class QLineEdit;
class QTextBrowser;

namespace lmms
{

class AideSurface;

namespace gui
{

//! A window in which the user writes to their cogent and reads its replies.
//! It only shows the chat: what the cogent sees and does is AideSurface's.
class AideChatView : public QWidget
{
	Q_OBJECT
public:
	explicit AideChatView(AideSurface* surface);

private:
	void append(const QString& role, const QString& name, const QString& text);
	void send();

	AideSurface* m_surface;
	QTextBrowser* m_messages;
	QLineEdit* m_input;
	QLabel* m_status;
};

} // namespace gui

} // namespace lmms

#endif // LMMS_GUI_AIDE_CHAT_VIEW_H
