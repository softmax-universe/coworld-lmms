/*
 * AideSession.h - one song, worked on from several copies of LMMS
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

#ifndef LMMS_AIDE_SESSION_H
#define LMMS_AIDE_SESSION_H

#include <QElapsedTimer>
#include <QHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QObject>
#include <QTemporaryDir>
#include <QTimer>
#include <functional>

#include "lmms_export.h"

class QWebSocket;
class QWebSocketServer;

namespace lmms
{

class AideSurface;

/*! The session this copy of LMMS is in.
 *
 *  A session is private until its owner makes it public: only they and
 *  their cogent work on the song. A public session is a server in the
 *  owner's LMMS, which other copies of LMMS join, each with its own person
 *  and cogent. Everyone has the whole song, and the owner's copy is the
 *  one that counts.
 *
 *  The song travels whole, and is taken in unit by unit: a control's value, a
 *  clip, a track's own settings. The owner's copy has a revision number. A
 *  copy that changed the song proposes its project, naming the revision it
 *  started from and the units it changed. The owner takes each unit that
 *  nobody else changed since and nobody else is working on, tells the
 *  proposer which it did not take, and sends the song to the others. The
 *  owner's own changes are never proposals, so in a conflict they stand.
 *
 *  The owner keeps every revision as a version, and can go back to any of
 *  them, which is a new revision in turn. An owner who reviews has what
 *  the others changed wait until they take it or decline it.
 *
 *  The session also has a chat that every person and every cogent in it
 *  reads and writes.
 *
 *  Publishing saves the project and then moves to a copy of it, so the
 *  session works on a fork and the owner's file stays as it was. Leaving a
 *  session keeps the song as it was at that moment, as a fork of one's own.
 *
 *  doc/aide-session.md has the frames.
 */
class LMMS_EXPORT AideSession : public QObject
{
	Q_OBJECT
public:
	enum class Mode
	{
		Private, //!< Only this copy of LMMS.
		Public,  //!< This copy is the owner's: others join it.
		Joining, //!< On the way into someone's session.
		Joined   //!< In someone's session.
	};

	explicit AideSession(QObject* parent = nullptr);
	~AideSession() override;

	Mode mode() const { return m_mode; }
	//! The session's name, the address others join it at, and the revision of the song this copy has.
	const QString& title() const { return m_title; }
	//! Who this copy is in the session, as its messages' `member` says: `owner`, `guest1`... Empty in none.
	const QString& me() const { return m_me; }
	const QString& address() const { return m_address; }
	//! The code a public session has on the relay, once the relay gave it one: who knows it can join.
	const QString& code() const { return m_code; }
	//! The relay where sessions are listed and reached, or empty when none is set.
	QString relay() const;
	void setRelay(const QString& relay);
	//! Asks the relay for the public sessions. `listed` says when `sessions` has them.
	void browse();
	//! The public sessions the relay last told of, as `{code, title, owner, members}`.
	const QJsonArray& sessions() const { return m_sessions; }
	int revision() const { return m_revision; }
	//! Everyone in the session as `{id, name, owner}`, the owner first.
	const QJsonArray& members() const { return m_members; }
	//! The chat as `{seq, from, kind, text, at, yours}`, oldest first. `kind` is `person`, `cogent` or `session`.
	const QJsonArray& messages() const { return m_messages; }
	//! What this copy's person is called in a session.
	QString name() const;
	void setName(const QString& name);
	//! Where the session stands, in words for the person.
	QString status() const;
	//! All of the above as the `session` sensor reports it.
	QJsonObject describe() const;

	/*! Makes the session public. The project is saved to its file if it has
	 *  one, and then to a copy in the sessions folder, which is the project
	 *  from then on. False, with `why`, when that or the server failed. */
	bool publish(const QString& title = {}, QString* why = nullptr, bool listed = true);
	//! Ends a public session: the others are sent away with the song as it is, and this copy keeps it.
	void makePrivate();
	/*! Joins the session at `address`: a code of six letters and digits, which is
	 *  looked up on the relay, or the owner's own address as their window shows it.
	 *  The project here is replaced by the session's song. With `forkOnly`
	 *  this copy leaves again as soon as it has the song, and with
	 *  `thenPublish` it publishes that fork as a session of its own. */
	void join(const QString& address, bool forkOnly = false, bool thenPublish = false);
	//! Leaves someone's session. The song stays as it is here: a fork.
	void leave();
	//! Says something in the session's chat. False in a private session.
	bool say(const QString& text, const QString& kind = "person");

	/*! The owner's versions of the song, oldest first, as `{revision, by, at, what}`: what each changed, in words.
	 *  Several changes in a row by one person within a minute are one version, unless one removed a track. Each
	 *  is also a project file in `versionsFolder`. */
	QJsonArray versions() const;
	const QString& versionsFolder() const { return m_versionsFolder; }
	//! The owner makes the song what it was at this version, for everyone. That is a new revision, so it can be
	//! gone back on as well. False, with `why`, when it cannot be done.
	bool restoreVersion(int revision, QString* why = nullptr);
	//! Whether what the others change waits until the owner takes it.
	bool review() const;
	void setReview(bool review);
	//! What waits for the owner, as `{member, name, at, what}`: one for each guest, with all they changed so far.
	QJsonArray waiting() const;
	//! The owner takes what waits from this member, or declines it.
	void decide(const QString& member, bool takeIt);
	//! Whether what this copy changed in someone's session waits for its owner.
	bool held() const { return m_held; }

	//! The project as it is now, in the form it is saved in: XML. Empty when it could not be written.
	//! With `withIds` each object's id is in it, as a session sends the song.
	QString projectXml(bool withIds = false);
	//! Replaces the project with this one. False when `xml` is not a project.
	bool loadProjectXml(const QString& xml, const QString& fileName);

	//! Asked before the song is read or replaced: true while that would disturb LMMS.
	void setBusy(std::function<bool()> busy) { m_busy = std::move(busy); }
	//! Something may have changed the song: look soon.
	void touch();

signals:
	//! Anything `describe` reports changed.
	void changed();
	//! A message joined the chat.
	void messageAdded(const QJsonObject& message);
	//! The song here was replaced by the session's, at this revision.
	void songReplaced(int revision);
	//! Joining or publishing did not work, or the session ended.
	void failed(const QString& why);
	//! The relay answered `browse`.
	void listed();

private:
	struct Change
	{
		QSet<QString> parts; //!< The units of the song a revision changed. `*` is all of it.
		QString by, member;
	};
	struct Proposal
	{
		QString from; //!< The guest's link.
		QString member, who;
		int number; //!< The guest's own number for it, which the answer names.
		int base;
		QString content;
		QSet<QString> parts; //!< The parts of the song the guest changed, or empty for all of it.
		QDateTime at = QDateTime::currentDateTimeUtc();
		QStringList what = {}; //!< What it changes, in words, when it waits for the owner.
	};
	struct Version
	{
		int revision;
		QString by;
		QDateTime began, at;
		QStringList what;
		QByteArray song; //!< As an .mmpz file holds it.
		QString file;
		bool apart; //!< What comes next is a version of its own, whoever made it.
	};

	void tick();
	bool idle() const;
	bool readLocal(QString& content);
	bool replaceSong(const QString& content);
	bool bring(const QString& mine, const QString& target, const QSet<QString>& keys);
	bool takeIn(const QString& mine, const QString& content, const QSet<QString>& keys, QSet<QString>* unmerged = nullptr);
	void rebase();
	void newRevision(const QString& content, QSet<QString> parts);
	void record(const QSet<QString>& parts, const QString& by, const QString& member, const QString& except = {}, bool apart = false);
	void keepVersion(const QString& by, bool apart);
	void consider(Proposal proposal);
	void watchHolds();
	void hold(const QString& member, const QSet<QString>& keys);
	QString nameOf(const QString& member) const;
	QJsonArray editing() const;
	QString working() const;
	void note(const QString& text);
	void notTaken(const QJsonArray& dropped, int revision);
	void take(const Proposal& proposal);

	void accepted(QWebSocket* socket);
	void hostOnRelay();
	void fromRelay(const QJsonObject& frame);
	void fromGuest(const QString& link, const QJsonObject& frame);
	void guestLeft(const QString& link);
	void sendGuest(const QString& link, const QJsonObject& frame);
	void fromOwner(const QJsonObject& frame);
	void addMessage(const QJsonObject& message);
	QJsonObject stamped(const QString& from, const QString& member, const QString& kind, const QString& text);
	void tellMembers();
	void toAll(const QJsonObject& frame, const QString& except = {});
	void reset(Mode mode);

	Mode m_mode = Mode::Private;
	QString m_title, m_address, m_id, m_owner, m_changedBy;
	//! This copy in the session: `owner`, or the id the owner gave it.
	QString m_me;
	int m_revision = 0;
	QJsonArray m_members, m_messages;
	int m_seq = 0;

	// The owner's side.
	QWebSocketServer* m_server = nullptr;
	//! A guest's link is the way to it: `d` and a number for a socket of its own, `r` and the relay's name
	//! for one that came through the relay.
	QHash<QString, QWebSocket*> m_links;
	QHash<QString, QJsonObject> m_guests; // By link, those that have said who they are.
	int m_linkCount = 0;
	//! The owner's socket to the relay, the code the relay gave, and whether the relay lists the session.
	QWebSocket* m_relay = nullptr;
	QString m_code;
	bool m_listed = false;
	//! What an address must carry to be let in.
	QString m_key;
	QList<Proposal> m_proposals;
	//! What each of the last revisions changed.
	QHash<int, Change> m_changes;
	//! Who is working on which unit, by the unit: the member who said so first.
	QHash<QString, QString> m_holders;
	int m_guestCount = 0;
	QList<Version> m_versions;
	QString m_versionsFolder;
	//! What guests proposed and the owner has not decided on, one for each guest.
	QList<Proposal> m_undecided;

	// The guest's side.
	QWebSocket* m_socket = nullptr;
	bool m_forkOnly = false, m_thenPublish = false;
	//! The code this copy enters on the relay, when it joins by one.
	QString m_viaCode;
	QJsonArray m_sessions;
	//! The newest song the owner sent that is not loaded yet, and its revision.
	QString m_arrived;
	int m_arrivedRevision = -1;
	QString m_arrivedBy;
	//! The song as the owner sent it when it was last loaded here.
	QString m_loaded;
	//! The file name the session's song gets here when it is first loaded.
	QString m_joinFile;
	//! Why the owner said the session ended.
	QString m_ended;
	//! The parts the songs that arrived since the last load changed, and whether one of them must be loaded whole.
	QSet<QString> m_arrivedParts;
	bool m_arrivedWhole = false;
	//! What this copy proposed and has no answer to yet, and whether a song was taken in since.
	QString m_proposed;
	QSet<QString> m_proposedParts;
	bool m_waiting = false;
	//! How many proposals this copy has sent, the revision the last one started from, and whether the owner said
	//! that it waits for their decision. What else is changed here meanwhile is proposed together with it.
	int m_sent = 0, m_proposedBase = -1;
	bool m_held = false;
	//! Parts changed here that the session's song does not have yet, though `m_synced` does.
	QSet<QString> m_ahead;

	// What is being worked on. Here: what a checkpoint said was touched, what has changed and is not sent,
	// and what the session was last told of the two. In the session: each member's units, by the member.
	QSet<QString> m_touched, m_pending, m_holding;
	QElapsedTimer m_sinceTouch;
	int m_holdEdits = -1;
	QJsonObject m_editing;
	//! What the owner last did not take of this copy's changes, as `{revision, parts}`.
	QJsonObject m_notTaken;

	// Telling a change of the song. Everything is compared without the windows' places, which are each copy's own.
	QString m_synced;   //!< The song as the session has it.
	QString m_seen;     //!< As it was at the last look: sent once it rests.
	QString m_localXml; //!< As this copy last wrote it, with its windows' places.
	bool m_settle = false;
	bool m_wasPlaying = false;
	int m_edits = -1;
	QElapsedTimer m_sinceEdit, m_sinceLook;
	QTimer m_timer;
	QTemporaryDir m_folder;
	std::function<bool()> m_busy;
};

//! Registers the session with the cogent: the `session` and `session_chat` sensors, `session_say`, and the
//! project as a file the cogent can keep (`project_file`) and give back (`load_project_file`). In AideSession.cpp.
void registerAideSession(AideSurface& surface, AideSession& session);

} // namespace lmms

#endif // LMMS_AIDE_SESSION_H
