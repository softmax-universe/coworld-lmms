/*
 * AideChatView.cpp - the chat with the user's cogent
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

#include "AideChatView.h"

#include <QLabel>
#include <QLineEdit>
#include <QMdiSubWindow>
#include <QScrollBar>
#include <QTextBrowser>
#include <QVBoxLayout>

#include "AideSurface.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "SubWindow.h"

namespace lmms::gui
{

AideChatView::AideChatView(AideSurface* surface) :
	m_surface(surface),
	m_messages(new QTextBrowser(this)),
	m_input(new QLineEdit(this)),
	m_status(new QLabel(this))
{
	setWindowTitle(tr("Cogent"));
	setMinimumSize(280, 200);
	m_messages->setOpenExternalLinks(true);
	m_input->setPlaceholderText(tr("Write to your cogent..."));
	m_status->setWordWrap(true);
	m_status->setText(surface->status());

	auto* layout = new QVBoxLayout(this);
	layout->setContentsMargins(4, 4, 4, 4);
	layout->setSpacing(4);
	layout->addWidget(m_messages, 1);
	layout->addWidget(m_status);
	layout->addWidget(m_input);

	connect(m_input, &QLineEdit::returnPressed, this, &AideChatView::send);
	connect(surface, &AideSurface::chatMessage, this, &AideChatView::append);
	connect(surface, &AideSurface::chatCleared, m_messages, &QTextBrowser::clear);
	connect(surface, &AideSurface::statusChanged, m_status, &QLabel::setText);
	connect(surface, &AideSurface::chatBusy, this, [this](bool busy) {
		m_status->setText(busy ? tr("Your cogent is working...") : m_surface->status());
	});

	QMdiSubWindow* window = getGUI()->mainWindow()->addWindowedWidget(this);
	window->setAttribute(Qt::WA_DeleteOnClose, false);
	window->resize(360, 420);
	// Hidden until the user opens it from the View menu or the toolbar.
	parentWidget()->hide();
}

void AideChatView::append(const QString& role, const QString& name, const QString& text)
{
	const QString who = role == "user" ? tr("You") : (name.isEmpty() ? tr("Cogent") : name);
	m_messages->append(QString("<p><b>%1</b><br>%2</p>").arg(who.toHtmlEscaped(),
		text.toHtmlEscaped().replace("\n", "<br>")));
	m_messages->verticalScrollBar()->setValue(m_messages->verticalScrollBar()->maximum());
}

void AideChatView::send()
{
	const QString text = m_input->text().trimmed();
	if (text.isEmpty()) { return; }
	m_input->clear();
	m_surface->sendChat(text);
}

} // namespace lmms::gui
