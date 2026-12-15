/*
 * AideSessionView.cpp - the window of the session: who is in it, and its chat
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

#include "AideSessionView.h"

#include <QCheckBox>
#include <QDateTime>
#include <QDir>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMdiSubWindow>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollBar>
#include <QTextBrowser>
#include <QTimer>
#include <QVBoxLayout>

#include <QTabWidget>

#include "AideChatView.h"
#include "AideDescribe.h"
#include "AideSession.h"
#include "AideSurface.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "SubWindow.h"

namespace lmms::gui
{

AideSessionView::AideSessionView(AideSession* session, AideSurface* surface) :
	m_session(session),
	m_status(new QLabel(this)),
	m_publish(new QPushButton(this)),
	m_join(new QPushButton(tr("Join..."), this)),
	m_fork(new QPushButton(tr("Fork..."), this)),
	m_leave(new QPushButton(tr("Leave"), this)),
	m_name(new QLineEdit(this)),
	m_relay(new QLineEdit(this)),
	m_list(new QCheckBox(tr("List it"), this)),
	m_sessions(new QListWidget(this)),
	m_refresh(new QPushButton(tr("Refresh"), this)),
	m_refreshing(new QTimer(this)),
	m_chats(new QTabWidget(this)),
	m_cogent(new AideChatView(surface, false)),
	m_messages(new QTextBrowser(this)),
	m_input(new QLineEdit(this)),
	m_history(new QWidget(this)),
	m_review(new QCheckBox(tr("Ask me before others' changes go in"), m_history)),
	m_waiting(new QListWidget(m_history)),
	m_take(new QPushButton(tr("Take"), m_history)),
	m_decline(new QPushButton(tr("Decline"), m_history)),
	m_versions(new QListWidget(m_history)),
	m_restore(new QPushButton(tr("Go back to this version"), m_history)),
	m_surface(surface)
{
	m_input->setObjectName("everyone_input");
	setWindowTitle(tr("Session"));
	setMinimumSize(300, 240);
	m_status->setWordWrap(true);
	// The address is there to be copied and given to someone.
	m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
	m_join->setToolTip(tr("Work on someone's song with them: the project here is replaced by theirs"));
	m_fork->setToolTip(tr("Take a session's song as a song of your own"));
	m_leave->setToolTip(tr("Leave the session and keep the song as it is now"));
	m_name->setToolTip(tr("What the others in a session see you as"));
	m_messages->setOpenLinks(false);
	m_relay->setToolTip(tr("Where public sessions are listed and reached, as ws://host:port. Empty: sessions are joined at their owner's address only"));
	m_relay->setPlaceholderText(tr("ws://host:port"));
	m_list->setChecked(true);
	m_list->setToolTip(tr("Show the session in the relay's list of public sessions. Without this, only those you give the code or the address can join"));
	m_sessions->setToolTip(tr("The public sessions on the relay. Choose one, then Join or Fork"));
	m_sessions->setMaximumHeight(110);
	// By these names a test finds them.
	m_publish->setObjectName("publish");
	m_join->setObjectName("join");
	m_fork->setObjectName("fork");
	m_leave->setObjectName("leave");
	m_sessions->setObjectName("sessions");
	m_refresh->setObjectName("refresh");
	m_chats->setObjectName("chats");
	m_messages->setObjectName("everyone");

	auto* buttons = new QHBoxLayout;
	buttons->addWidget(m_publish);
	buttons->addWidget(m_list);
	buttons->addWidget(m_join);
	buttons->addWidget(m_fork);
	buttons->addWidget(m_leave);
	buttons->addStretch(1);
	auto* nameRow = new QHBoxLayout;
	nameRow->addWidget(new QLabel(tr("Your name"), this));
	nameRow->addWidget(m_name, 1);
	nameRow->addWidget(new QLabel(tr("Relay"), this));
	nameRow->addWidget(m_relay, 2);
	nameRow->addWidget(m_refresh);
	auto* layout = new QVBoxLayout(this);
	layout->setContentsMargins(4, 4, 4, 4);
	layout->setSpacing(4);
	layout->addWidget(m_status);
	layout->addLayout(buttons);
	layout->addLayout(nameRow);
	layout->addWidget(m_sessions);
	// Two chats: with everyone in the session, and with one's own cogent, which nobody else reads.
	auto* everyone = new QWidget(this);
	auto* everyoneLayout = new QVBoxLayout(everyone);
	everyoneLayout->setContentsMargins(0, 0, 0, 0);
	everyoneLayout->setSpacing(4);
	everyoneLayout->addWidget(m_messages, 1);
	everyoneLayout->addWidget(m_input);
	m_chats->addTab(everyone, tr("Everyone"));
	m_chats->addTab(m_cogent, tr("Your cogent"));
	m_chats->setTabToolTip(0, tr("The session's chat: every person and every cogent in it reads and writes here"));
	m_chats->setTabToolTip(1, tr("Between you and your own cogent: nobody else in the session reads this"));
	layout->addWidget(m_chats, 1);

	m_history->setObjectName("history");
	m_review->setObjectName("review");
	m_waiting->setObjectName("waiting");
	m_take->setObjectName("take");
	m_decline->setObjectName("decline");
	m_versions->setObjectName("versions");
	m_restore->setObjectName("restore");
	m_review->setToolTip(tr("What the others and their cogents change waits here until you take it. Until then it is in their own copy only"));
	m_take->setToolTip(tr("Put these changes into the session's song. The song as it is now stays a version, so you can go back"));
	m_decline->setToolTip(tr("Leave the song as it is. They are told, and keep a copy of the song with their changes"));
	m_restore->setToolTip(tr("Make the song what it was then, for everyone. The song as it is now stays a version too"));
	m_waiting->setMaximumHeight(64);
	for (QListWidget* list : {m_waiting, m_versions})
	{
		list->setWordWrap(true);
		list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	}
	auto* decisions = new QHBoxLayout;
	decisions->addWidget(m_take);
	decisions->addWidget(m_decline);
	decisions->addStretch(1);
	auto* restoring = new QHBoxLayout;
	restoring->addWidget(m_restore);
	restoring->addStretch(1);
	auto* historyLayout = new QVBoxLayout(m_history);
	historyLayout->setContentsMargins(4, 4, 4, 4);
	historyLayout->setSpacing(4);
	historyLayout->addWidget(m_review);
	historyLayout->addWidget(m_waiting);
	historyLayout->addLayout(decisions);
	historyLayout->addWidget(m_versions, 1);
	historyLayout->addLayout(restoring);
	m_chats->addTab(m_history, tr("Versions"));
	connect(m_review, &QCheckBox::clicked, m_session, &AideSession::setReview);
	connect(m_take, &QPushButton::clicked, this, [this] { decide(true); });
	connect(m_decline, &QPushButton::clicked, this, [this] { decide(false); });
	connect(m_waiting, &QListWidget::itemSelectionChanged, this, &AideSessionView::drawVersions);
	connect(m_versions, &QListWidget::itemSelectionChanged, this, &AideSessionView::drawVersions);
	connect(m_restore, &QPushButton::clicked, this, [this] {
		if (!m_versions->currentItem()) { return; }
		QString why;
		if (!m_session->restoreVersion(m_versions->currentItem()->data(Qt::UserRole).toInt(), &why))
		{
			QMessageBox::warning(this, tr("Session"), why);
		}
	});

	connect(m_publish, &QPushButton::clicked, this, &AideSessionView::publishOrNot);
	connect(m_join, &QPushButton::clicked, this, &AideSessionView::join);
	connect(m_fork, &QPushButton::clicked, this, &AideSessionView::fork);
	connect(m_leave, &QPushButton::clicked, m_session, &AideSession::leave);
	connect(m_name, &QLineEdit::editingFinished, this, [this] {
		if (m_name->text().simplified() != m_session->name()) { m_session->setName(m_name->text()); }
	});
	connect(m_relay, &QLineEdit::editingFinished, this, [this] {
		if (m_relay->text().trimmed() != m_session->relay()) { m_session->setRelay(m_relay->text()); }
		m_session->browse();
	});
	connect(m_refresh, &QPushButton::clicked, m_session, &AideSession::browse);
	connect(m_session, &AideSession::listed, this, &AideSessionView::drawSessions);
	connect(m_sessions, &QListWidget::itemDoubleClicked, this, &AideSessionView::join);
	// The list is kept fresh while someone can see it and has use for it.
	m_refreshing->setInterval(3000);
	connect(m_refreshing, &QTimer::timeout, this, [this] {
		if (isVisible() && m_session->mode() == AideSession::Mode::Private && !m_session->relay().isEmpty()) { m_session->browse(); }
	});
	m_refreshing->start();
	connect(m_input, &QLineEdit::returnPressed, this, &AideSessionView::send);
	connect(m_session, &AideSession::changed, this, &AideSessionView::draw);
	connect(m_session, &AideSession::failed, this, [this](const QString& why) {
		m_note = why;
		draw();
	});
	draw();

	QMdiSubWindow* window = getGUI()->mainWindow()->addWindowedWidget(this);
	window->setAttribute(Qt::WA_DeleteOnClose, false);
	window->resize(380, 420);
	// Hidden until the user opens it from the View menu or the toolbar.
	parentWidget()->hide();
}

void AideSessionView::draw()
{
	using Mode = AideSession::Mode;
	const Mode mode = m_session->mode();
	if (mode == Mode::Public || mode == Mode::Joined) { m_note.clear(); }
	m_status->setText(m_note.isEmpty() ? m_session->status() : m_session->status() + "\n" + m_note);
	m_publish->setText(mode == Mode::Public ? tr("Make private") : tr("Make public"));
	m_publish->setToolTip(mode == Mode::Public ? tr("End the session: the others keep the song as it is now")
		: tr("Save the project, and let others join a copy of it"));
	m_publish->setEnabled(mode == Mode::Private || mode == Mode::Public);
	m_join->setEnabled(mode == Mode::Private);
	m_fork->setEnabled(mode == Mode::Private || mode == Mode::Joined);
	m_leave->setEnabled(mode == Mode::Joining || mode == Mode::Joined);
	m_name->setEnabled(mode == Mode::Private);
	if (!m_name->hasFocus()) { m_name->setText(m_session->name()); }
	m_relay->setEnabled(mode == Mode::Private);
	if (!m_relay->hasFocus()) { m_relay->setText(m_session->relay()); }
	m_list->setVisible(mode == Mode::Private && !m_session->relay().isEmpty());
	m_sessions->setVisible(mode == Mode::Private && !m_session->relay().isEmpty());
	m_refresh->setVisible(m_sessions->isVisibleTo(this));
	const bool inSession = mode == Mode::Public || mode == Mode::Joined;
	m_input->setEnabled(inSession);
	m_input->setPlaceholderText(inSession ? tr("Write to everyone in the session...") : tr("The chat is the session's: make it public or join one."));

	drawVersions();

	// The user and their cogent have the colour here that they have in the session's chat.
	m_cogent->setAccent(AideChatView::accentOf(m_session->me()));

	// Each person has a colour, and their cogent has the same: the person's messages are filled with it and
	// the cogent's are framed in it.
	const QPalette colors = m_messages->palette();
	QString html;
	for (const auto& each : m_session->messages())
	{
		const QJsonObject message = each.toObject();
		const QString kind = message.value("kind").toString();
		const QString text = message.value("text").toString();
		if (kind == "session")
		{
			html += QString("<p align=\"center\"><i>%1</i></p>").arg(text.toHtmlEscaped().replace("\n", "<br>"));
			continue;
		}
		const QString from = message.value("from").toString();
		const bool yours = message.value("yours").toBool();
		const bool cogent = kind == "cogent";
		const QString who = cogent ? (yours ? tr("Your cogent") : tr("%1's cogent").arg(from)) : (yours ? tr("%1 (you)").arg(from) : from);
		html += AideChatView::bubble(colors, AideChatView::accentOf(message.value("member").toString()), cogent, yours, who, text);
	}
	if (html != m_drawn)
	{
		m_drawn = html;
		m_messages->setHtml(html);
		m_messages->verticalScrollBar()->setValue(m_messages->verticalScrollBar()->maximum());
	}
}

// The owner's tab. What was chosen in its lists stays chosen.
void AideSessionView::drawVersions()
{
	const bool owner = m_session->mode() == AideSession::Mode::Public;
	m_chats->setTabVisible(m_chats->indexOf(m_history), owner);
	const QJsonArray waiting = m_session->waiting(), versions = m_session->versions();
	const auto when = [](const QJsonObject& each) {
		return QDateTime::fromString(each.value("at").toString(), Qt::ISODate).toLocalTime().toString("HH:mm:ss");
	};
	const auto words = [](const QJsonObject& each) {
		QStringList what;
		for (const auto& one : each.value("what").toArray()) { what.append(one.toString()); }
		return what;
	};
	const auto fill = [](QListWidget* list, const QString& line, const QStringList& what, const QVariant& id, const QVariant& chosen) {
		// The first few, so that a long one leaves room for the others. All of them are in the tooltip.
		QString shown = QStringList(what.mid(0, 4)).join("; ");
		if (what.size() > 4) { shown += tr("; and %1 more").arg(what.size() - 4); }
		auto* item = new QListWidgetItem(shown.isEmpty() ? line : line + ": " + shown, list);
		item->setToolTip(what.join("\n"));
		item->setData(Qt::UserRole, id);
		if (id == chosen) { list->setCurrentItem(item); }
	};
	if (waiting != m_drawnWaiting)
	{
		m_drawnWaiting = waiting;
		const QSignalBlocker quiet(m_waiting);
		const QVariant chosen = m_waiting->currentItem() ? m_waiting->currentItem()->data(Qt::UserRole) : QVariant();
		m_waiting->clear();
		for (const auto& each : waiting)
		{
			const QJsonObject one = each.toObject();
			fill(m_waiting, tr("%1, %2").arg(one.value("name").toString(), when(one)), words(one), one.value("member").toString(), chosen);
		}
		// With one there is nothing to choose.
		if (!m_waiting->currentItem() && m_waiting->count() > 0) { m_waiting->setCurrentRow(0); }
	}
	if (versions != m_drawnVersions)
	{
		m_drawnVersions = versions;
		const QSignalBlocker quiet(m_versions);
		const QVariant chosen = m_versions->currentItem() ? m_versions->currentItem()->data(Qt::UserRole) : QVariant();
		m_versions->clear();
		for (qsizetype index = versions.size() - 1; index >= 0; --index)
		{
			const QJsonObject one = versions.at(index).toObject();
			QString line = tr("%1. %2, %3").arg(one.value("revision").toInt()).arg(one.value("by").toString(), when(one));
			if (index == versions.size() - 1) { line += " " + tr("(now)"); }
			fill(m_versions, line, index == 0 ? QStringList(tr("the song as it was made public")) : words(one), one.value("revision").toInt(), chosen);
		}
	}
	m_review->setChecked(m_session->review());
	const bool any = !waiting.isEmpty();
	m_waiting->setVisible(any);
	m_take->setVisible(any);
	m_decline->setVisible(any);
	m_take->setEnabled(m_waiting->currentItem());
	m_decline->setEnabled(m_waiting->currentItem());
	m_restore->setEnabled(m_versions->currentRow() > 0);
	m_chats->setTabText(m_chats->indexOf(m_history), any ? tr("Versions (%1 waiting)").arg(waiting.size()) : tr("Versions"));
	m_chats->setTabToolTip(m_chats->indexOf(m_history), owner
		? tr("What the song was before, and what others changed that waits for you. Each version is also a project file in %1")
			.arg(QDir::toNativeSeparators(m_session->versionsFolder())) : QString());
}

void AideSessionView::decide(bool takeIt)
{
	if (m_waiting->currentItem()) { m_session->decide(m_waiting->currentItem()->data(Qt::UserRole).toString(), takeIt); }
}

// The relay's list, with the session that was chosen still chosen.
void AideSessionView::drawSessions()
{
	const QString chosen = m_sessions->currentItem() ? m_sessions->currentItem()->data(Qt::UserRole).toString() : QString();
	m_sessions->clear();
	for (const auto& each : m_session->sessions())
	{
		const QJsonObject session = each.toObject();
		auto* item = new QListWidgetItem(tr("%1, by %2 (%n in it)", nullptr, session.value("members").toInt())
			.arg(session.value("title").toString(), session.value("owner").toString()), m_sessions);
		item->setData(Qt::UserRole, session.value("code").toString());
		if (session.value("code").toString() == chosen) { m_sessions->setCurrentItem(item); }
	}
}

void AideSessionView::publishOrNot()
{
	if (m_session->mode() == AideSession::Mode::Public)
	{
		m_session->makePrivate();
		return;
	}
	QString why;
	if (!m_session->publish({}, &why, m_list->isChecked()))
	{
		m_note = why;
		draw();
	}
}

QString AideSessionView::askAddress(const QString& what)
{
	const QString given = QInputDialog::getText(this, tr("Session"), what).trimmed();
	return given;
}

QString AideSessionView::chosenOrAsked(const QString& what)
{
	if (m_sessions->isVisibleTo(this) && m_sessions->currentItem()) { return m_sessions->currentItem()->data(Qt::UserRole).toString(); }
	return askAddress(what);
}

void AideSessionView::join()
{
	const QString address = chosenOrAsked(tr("The code or the address of the session to join, as its owner's Session window shows it:"));
	if (address.isEmpty()) { return; }
	// The session's song takes the place of the project here: the user saves that first, or lets it go.
	if (!getGUI()->mainWindow()->mayChangeProject(true)) { return; }
	m_session->join(address);
}

void AideSessionView::fork()
{
	const bool joined = m_session->mode() == AideSession::Mode::Joined;
	QString address;
	if (!joined)
	{
		address = chosenOrAsked(tr("The code or the address of the session whose song to fork:"));
		if (address.isEmpty()) { return; }
	}
	QMessageBox ask(QMessageBox::Question, tr("Fork"),
		joined ? tr("You leave the session and keep its song as a song of your own. Is your fork private, or a session others can join?")
			: tr("You take the session's song as a song of your own, without joining. Is your fork private, or a session others can join?"),
		QMessageBox::NoButton, this);
	QAbstractButton* privately = ask.addButton(tr("Private"), QMessageBox::AcceptRole);
	QAbstractButton* publicly = ask.addButton(tr("Public"), QMessageBox::AcceptRole);
	ask.addButton(QMessageBox::Cancel);
	ask.exec();
	if (ask.clickedButton() != privately && ask.clickedButton() != publicly) { return; }
	const bool thenPublish = ask.clickedButton() == publicly;
	if (joined)
	{
		const QString title = m_session->title();
		m_session->leave();
		QString why;
		if (thenPublish && !m_session->publish(title, &why))
		{
			m_note = why;
			draw();
		}
		return;
	}
	if (!getGUI()->mainWindow()->mayChangeProject(true)) { return; }
	m_session->join(address, true, thenPublish);
}

void AideSessionView::send()
{
	const QString text = m_input->text().trimmed();
	if (text.isEmpty()) { return; }
	if (!m_session->say(text)) { return; }
	m_input->clear();
	// Their own cogent is in the room too: it is given what its user said there, as a message of theirs. A
	// cogent works only when its user writes to it, so reading the room's chat alone would not make it answer.
	// What the others say is not passed on: nobody but its user gives a cogent work.
	softmax::aide::Aide* aide = m_surface->aide();
	if (!aide->connection().ready) { return; }
	QJsonObject context = aide::describeView();
	context.insert("said_in", "session_chat");
	aide->chat()->send(tr("[To everyone in the session] %1").arg(text), context);
}

} // namespace lmms::gui
