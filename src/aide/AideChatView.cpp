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

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMdiSubWindow>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QScrollBar>
#include <QTextBrowser>
#include <QVBoxLayout>

#include "AideDescribe.h"
#include "AideSurface.h"
#include "GuiApplication.h"
#include <QRegularExpression>

#include "MainWindow.h"
#include "SubWindow.h"

namespace lmms::gui
{

using softmax::aide::Aide;
using softmax::aide::AideChat;

namespace
{

// `share` of the way from one colour to the other.
QColor mixed(const QColor& from, const QColor& to, double share)
{
	return QColor::fromRgbF(from.redF() + (to.redF() - from.redF()) * share,
		from.greenF() + (to.greenF() - from.greenF()) * share, from.blueF() + (to.blueF() - from.blueF()) * share);
}

} // namespace

QColor AideChatView::accentOf(const QString& member)
{
	// Eight that are told apart on a dark panel and on a light one. The owner has the first, and the guests
	// the next in the order they came.
	static const char* const accents[] = {"#4f9dff", "#ff8a3d", "#3fc46f", "#e05cd8", "#e6b422", "#2fc4c0", "#ff5c7a", "#9d85ff"};
	static const QRegularExpression digits("(\\d+)$");
	const auto number = digits.match(member);
	const uint index = number.hasMatch() ? number.captured(1).toUInt() : (member.isEmpty() || member == "owner" ? 0 : qHash(member, 7));
	return QColor(accents[index % 8]);
}

QString AideChatView::bubble(const QPalette& colors, const QColor& accent, bool cogent, bool mine,
	const QString& name, const QString& text, const QString& note)
{
	const QColor base = colors.color(QPalette::Base);
	const QString words = QString("<b>%1</b><br>%2%3").arg(name.toHtmlEscaped(), text.toHtmlEscaped().replace("\n", "<br>"), note);
	// A person's is filled with their colour. Their cogent's has the panel's own shade, inside a frame of
	// that colour: a table of the colour around a table of the shade.
	const QString said = !cogent
		? QString("<td bgcolor=\"%1\">%2</td>").arg(mixed(base, accent, 0.45).name(), words)
		: QString("<td bgcolor=\"%1\"><table width=\"100%\" cellspacing=\"0\" cellpadding=\"6\"><tr><td bgcolor=\"%2\">%3</td></tr></table></td>")
			.arg(accent.name(), mixed(base, accent, 0.08).name(), words);
	const QString space = "<td width=\"15%\"></td>";
	return QString("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"%1\"><tr>%2%3</tr></table>")
		.arg(cogent ? "2" : "7", mine ? space : said, mine ? said : space);
}

void AideChatView::setAccent(const QColor& accent)
{
	if (accent == m_accent) { return; }
	m_accent = accent;
	draw();
}

AideChatView::AideChatView(AideSurface* surface, bool window) :
	m_aide(surface->aide()),
	m_messages(new QTextBrowser(this)),
	m_input(new QLineEdit(this)),
	m_status(new QLabel(this)),
	m_stop(new QPushButton(tr("Stop"), this))
{
	setWindowTitle(tr("Cogent"));
	setMinimumSize(280, 200);
	// The only links are this window's own, under a message that was not sent.
	m_messages->setOpenLinks(false);
	m_status->setWordWrap(true);
	m_stop->setToolTip(tr("Stop what your cogent is doing"));

	auto* statusRow = new QHBoxLayout;
	statusRow->addWidget(m_status, 1);
	statusRow->addWidget(m_stop);
	auto* layout = new QVBoxLayout(this);
	layout->setContentsMargins(4, 4, 4, 4);
	layout->setSpacing(4);
	layout->addWidget(m_messages, 1);
	layout->addLayout(statusRow);
	layout->addWidget(m_input);

	AideChat* chat = m_aide->chat();
	connect(m_input, &QLineEdit::returnPressed, this, &AideChatView::send);
	connect(m_stop, &QPushButton::clicked, chat, &AideChat::cancel);
	connect(m_messages, &QTextBrowser::anchorClicked, this, &AideChatView::followLink);
	connect(chat, &AideChat::changed, this, &AideChatView::draw);
	// The reader's place is theirs: only their own scrolling moves it. The bar's length follows the thread
	// late, as Qt lays it out, and changes with the panel's size, so the place is taken again each time.
	QScrollBar* bar = m_messages->verticalScrollBar();
	connect(bar, &QScrollBar::valueChanged, this, [this, bar](int value) {
		if (m_placing) { return; }
		m_place = value;
		m_atEnd = value == bar->maximum();
	});
	connect(bar, &QScrollBar::rangeChanged, this, &AideChatView::keepPlace);
	connect(m_aide, &Aide::connectionChanged, this, &AideChatView::drawStatus);
	draw();

	if (!window) { return; }
	QMdiSubWindow* own = getGUI()->mainWindow()->addWindowedWidget(this);
	own->setAttribute(Qt::WA_DeleteOnClose, false);
	own->resize(360, 420);
	// Hidden until the user opens it from the View menu or the toolbar.
	parentWidget()->hide();
}

// The thread as the cogent has it, then what the user wrote that it has not taken yet.
void AideChatView::draw()
{
	const AideChat* chat = m_aide->chat();
	// Told apart at a glance: the user's messages on the right, in the colour of a selection, and the
	// cogent's on the left, a shade off the panel's own. Both are taken from the theme LMMS wears.
	const QPalette colors = m_messages->palette();
	const auto paragraph = [&colors, this](bool user, const QString& text, const QString& note = {}) {
		// In a session's window: the colour this user and their cogent have in the session's chat.
		if (m_accent.isValid()) { return bubble(colors, m_accent, !user, user, user ? tr("You") : tr("Your cogent"), text, note); }
		const QColor back = mixed(colors.color(QPalette::Base),
			colors.color(user ? QPalette::Highlight : QPalette::Text), user ? 0.4 : 0.1);
		const QString said = QString("<td bgcolor=\"%1\"><b>%2</b><br>%3%4</td>").arg(back.name(),
			(user ? tr("You") : tr("Cogent")).toHtmlEscaped(), text.toHtmlEscaped().replace("\n", "<br>"), note);
		const QString space = "<td width=\"15%\"></td>";
		return QString("<table width=\"100%\" cellspacing=\"0\" cellpadding=\"7\"><tr>%1%2</tr></table>")
			.arg(user ? space : said, user ? said : space);
	};
	QString html;
	for (const auto& message : chat->messages())
	{
		html += paragraph(message.role == "user", message.text);
	}
	for (const auto& unsent : chat->pending())
	{
		const QString note = !unsent.error ? tr("Sending...").toHtmlEscaped()
			: QString("%1 <a href=\"retry:%2\">%3</a> · <a href=\"discard:%2\">%4</a>").arg(
				tr("Not sent: %1").arg(unsent.error->message).toHtmlEscaped(), unsent.id,
				tr("Send again").toHtmlEscaped(), tr("Discard").toHtmlEscaped());
		html += paragraph(true, unsent.text, "<br><i>" + note + "</i>");
	}
	// Drawn again only when it reads differently: what the cogent is doing also arrives as a change.
	if (html != m_drawn)
	{
		m_drawn = html;
		const QScopedValueRollback placing(m_placing, true);
		m_messages->setHtml(html);
		keepPlace();
	}
	// A question from the cogent is answered by the next message.
	const bool asked = !chat->messages().isEmpty() && chat->messages().last().role == "cogent" && chat->messages().last().asks;
	m_input->setPlaceholderText(asked ? tr("Answer your cogent...") : tr("Write to your cogent..."));
	drawStatus();
}

// What the cogent is doing, how its last work ended if it failed, or where the connection is.
void AideChatView::drawStatus()
{
	const auto& state = m_aide->chat()->state();
	if (state.busy) { m_status->setText(state.activity.isEmpty() ? tr("Your cogent is working...") : state.activity); }
	else if (state.error) { m_status->setText(state.error->message); }
	else { m_status->setText(m_aide->connection().status); }
	m_stop->setVisible(state.busy);
}

// At the end of the thread, where new messages arrive, or where the reader scrolled back to.
void AideChatView::keepPlace()
{
	const QScopedValueRollback placing(m_placing, true);
	QScrollBar* bar = m_messages->verticalScrollBar();
	bar->setValue(m_atEnd ? bar->maximum() : m_place);
}

void AideChatView::send()
{
	const QString text = m_input->text().trimmed();
	if (text.isEmpty()) { return; }
	m_input->clear();
	// Their own message is at the end, and they are brought to it.
	m_atEnd = true;
	// With what the user has in front of them as they send it: "this knob" means what is there now.
	m_aide->chat()->send(text, aide::describeView());
}

void AideChatView::followLink(const QUrl& link)
{
	if (link.scheme() == "retry") { m_aide->chat()->retry(link.path()); }
	else if (link.scheme() == "discard") { m_aide->chat()->discard(link.path()); }
}

} // namespace lmms::gui
