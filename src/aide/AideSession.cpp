/*
 * AideSession.cpp - one song, worked on from several copies of LMMS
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

#include "AideSession.h"

#include <QDateTime>
#include <QDir>
#include <QDomDocument>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QNetworkInterface>
#include <QRegularExpression>
#include <QUrl>
#include <QUrlQuery>
#include <QTextStream>
#include <QUuid>
#include <QWebSocket>
#include <QWebSocketServer>

#include "AideSurface.h"
#include "AutomationClip.h"
#include "Clip.h"
#include "DataFile.h"
#include "GuiApplication.h"
#include "Mixer.h"
#include "MixerView.h"
#include "PatternStore.h"
#include "Track.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "ProjectJournal.h"
#include "Song.h"

namespace lmms
{

namespace
{

// How often a copy looks whether there is something to send or to load, how long after an edit it keeps
// looking each time, and how often it looks when nothing said that the song was edited.
constexpr int TickMs = 250;
constexpr int HotMs = 3000;
constexpr int SweepMs = 3000;
// The port a public session listens on when LMMS_SESSION_PORT names no other. Any free one if it is taken.
constexpr quint16 DefaultPort = 7464;
constexpr int MessagesKept = 500;
// For how many revisions back the owner knows which parts each changed, to take a proposal made from one.
constexpr int RevisionsKept = 64;
constexpr int TextLimit = 16 * 1024;

// The elements of a project that carry a window's place, and the attributes that are the place. Where a
// window is and whether it is open is each copy's own: it is not part of the song that travels.
const QRegularExpression& windowTag()
{
	static const QRegularExpression tag(
		R"(<(trackcontainer|mixer|ControllerRackView|pianoroll|automationeditor|projectnotes)\b([^>]*)>)");
	return tag;
}
const QRegularExpression& placeAttribute()
{
	static const QRegularExpression attribute(R"lit(\s+(?:x|y|width|height|visible|maximized|minimized)="[^"]*")lit");
	return attribute;
}

// The project without its windows' places, and without what only a window has: which clip an editor shows.
QString withoutPlaces(const QString& whole)
{
	static const QRegularExpression editors(R"(\s*<(pianoroll|automationeditor|ControllerRackView)\b[^>]*?(/>|>.*?</\1>))",
		QRegularExpression::DotMatchesEverythingOption);
	QString xml = whole;
	xml.remove(editors);
	QString out;
	qsizetype from = 0;
	auto tags = windowTag().globalMatch(xml);
	while (tags.hasNext())
	{
		const auto tag = tags.next();
		out += xml.mid(from, tag.capturedStart() - from);
		out += "<" + tag.captured(1) + tag.captured(2).remove(placeAttribute()) + ">";
		from = tag.capturedEnd();
	}
	return out + xml.mid(from);
}

// A project that came without places, with those of `local`: each window stays where this copy has it.
QString withPlacesOf(const QString& content, const QString& local)
{
	QHash<QString, QStringList> places;
	auto mine = windowTag().globalMatch(local);
	while (mine.hasNext())
	{
		const auto tag = mine.next();
		QString place;
		auto attributes = placeAttribute().globalMatch(tag.captured(2));
		while (attributes.hasNext()) { place += attributes.next().captured(0); }
		places[tag.captured(1)].append(place);
	}
	QString out;
	qsizetype from = 0;
	QHash<QString, int> met;
	auto tags = windowTag().globalMatch(content);
	while (tags.hasNext())
	{
		const auto tag = tags.next();
		const QString name = tag.captured(1);
		out += content.mid(from, tag.capturedStart() - from);
		out += "<" + name + places.value(name).value(met[name]++) + tag.captured(2).remove(placeAttribute()) + ">";
		from = tag.capturedEnd();
	}
	return out + content.mid(from);
}

// ---- The parts of a song ----
//
// A song is told in parts, so that a change to one part is taken in without loading the rest again, and two
// people who change different parts both keep their change: `head` (tempo, time signature, master volume and
// pitch), `mixer`, `track:ID` for each track of the song, `order` (which tracks there are, and in which order)
// and `rest` (everything else). `*` stands for all of it.

struct Parts
{
	bool ok = false;
	QDomDocument document;
	QDomElement head, mixer;
	QStringList order;
	QHash<QString, QDomElement> tracks;
	QHash<QString, QString> text;
};

QString textOf(const QDomNode& node)
{
	QString text;
	QTextStream stream(&text);
	node.save(stream, 0);
	return text;
}

Parts partsOf(const QString& xml)
{
	Parts parts;
	if (!parts.document.setContent(xml)) { return parts; }
	const QDomElement root = parts.document.documentElement();
	if (root.tagName() != "lmms-project") { return parts; }
	QString rest;
	for (QDomElement top = root.firstChildElement(); !top.isNull(); top = top.nextSiblingElement())
	{
		if (top.tagName() == "head")
		{
			parts.head = top;
			parts.text.insert("head", textOf(top));
			continue;
		}
		if (top.tagName() != "song")
		{
			rest += textOf(top);
			continue;
		}
		for (QDomElement each = top.firstChildElement(); !each.isNull(); each = each.nextSiblingElement())
		{
			if (each.tagName() == "mixer")
			{
				parts.mixer = each;
				parts.text.insert("mixer", textOf(each));
			}
			else if (each.tagName() == "trackcontainer" && each.attribute("type") == "song")
			{
				for (QDomElement track = each.firstChildElement(); !track.isNull(); track = track.nextSiblingElement())
				{
					if (track.tagName() != "track")
					{
						if (!track.attribute("metadata").toInt()) { rest += textOf(track); }
						continue;
					}
					// A track is known by its id, which a song that travels carries.
					const QString id = track.firstChildElement("journallingObject").attribute("id");
					if (id.isEmpty() || parts.tracks.contains(id)) { return parts; }
					parts.order.append(id);
					parts.tracks.insert(id, track);
					parts.text.insert("track:" + id, textOf(track));
				}
			}
			else if (!each.attribute("metadata").toInt()) { rest += textOf(each); }
		}
	}
	parts.text.insert("rest", rest);
	parts.text.insert("order", parts.order.join(","));
	parts.ok = !parts.head.isNull();
	return parts;
}

// The parts in which two readings of the song differ. Both are this copy's own readings.
QSet<QString> changedParts(const QString& before, const QString& after)
{
	if (before == after) { return {}; }
	const Parts was = partsOf(before);
	const Parts is = partsOf(after);
	if (!was.ok || !is.ok) { return {"*"}; }
	QSet<QString> changed;
	for (auto part = is.text.constBegin(); part != is.text.constEnd(); ++part)
	{
		if (was.text.value(part.key()) != part.value()) { changed.insert(part.key()); }
	}
	for (auto part = was.text.constBegin(); part != was.text.constEnd(); ++part)
	{
		if (!is.text.contains(part.key())) { changed.insert(part.key()); }
	}
	return changed;
}

QJsonArray partList(const QSet<QString>& parts)
{
	QStringList sorted(parts.constBegin(), parts.constEnd());
	sorted.sort();
	return QJsonArray::fromStringList(sorted);
}

QSet<QString> partsIn(const QJsonValue& list)
{
	QSet<QString> parts;
	for (const auto& each : list.toArray()) { parts.insert(each.toString()); }
	return parts;
}

// ---- Ids that last ----
//
// Tracks and clips carry their ids in a song that travels. A knob does not: it is known by where it is, under
// its track or clip, or under the song or the mixer. Before the song is loaded or a part of it restored, the
// id of everything is noted by its place, and afterwards what is at the same place gets the id back.

void eachObject(QObject* object, const QString& place, const std::function<void(const QString&, JournallingObject*)>& visit)
{
	auto* journalled = dynamic_cast<JournallingObject*>(object);
	QString here = place;
	if (journalled && (dynamic_cast<Track*>(object) || dynamic_cast<Clip*>(object))) { here = "@" + QString::number(journalled->id()); }
	if (journalled) { visit(here, journalled); }
	QHash<QString, int> met;
	for (QObject* child : object->children())
	{
		QString step = child->metaObject()->className();
		if (const auto* model = qobject_cast<Model*>(child)) { step += ":" + model->displayName(); }
		eachObject(child, QString("%1/%2#%3").arg(here, step).arg(met[step]++), visit);
	}
}

void eachObject(const std::function<void(const QString&, JournallingObject*)>& visit)
{
	eachObject(Engine::getSong(), "song", visit);
	eachObject(Engine::mixer(), "mixer", visit);
	eachObject(Engine::patternStore(), "patterns", visit);
}

QHash<QString, jo_id_t> idsByPlace()
{
	QHash<QString, jo_id_t> ids;
	eachObject([&ids](const QString& place, JournallingObject* object) { ids.insert(place, object->id()); });
	return ids;
}

void giveIdsBack(const QHash<QString, jo_id_t>& ids)
{
	ProjectJournal* journal = Engine::projectJournal();
	eachObject([&ids, journal](const QString& place, JournallingObject* object) {
		const auto had = ids.constFind(place);
		if (had != ids.constEnd() && *had != object->id() && !journal->journallingObject(*had)) { object->takeId(*had); }
	});
}

bool isProject(const QString& xml)
{
	QDomDocument document;
	if (!document.setContent(xml)) { return false; }
	const QDomElement root = document.documentElement();
	return root.tagName() == "lmms-project" && root.attribute("type") == "song";
}

// A project as it travels in a frame, and as an .mmpz file holds it.
QString packed(const QString& xml) { return QString::fromLatin1(qCompress(xml.toUtf8()).toBase64()); }
QString unpacked(const QString& base64)
{
	const QByteArray bytes = QByteArray::fromBase64(base64.toLatin1());
	if (bytes.isEmpty()) { return {}; }
	// An .mmp file is the XML itself.
	if (bytes.trimmed().startsWith('<')) { return QString::fromUtf8(bytes); }
	return QString::fromUtf8(qUncompress(bytes));
}

void sendTo(QWebSocket* socket, const QJsonObject& frame)
{
	if (socket) { socket->sendTextMessage(QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact))); }
}

QString sessionsFolder()
{
	const QString named = qEnvironmentVariable("LMMS_SESSION_DIR");
	return named.isEmpty() ? QDir(ConfigManager::inst()->userProjectsDir()).filePath("sessions") : named;
}

// A name that is a file name on any system.
QString fileSafe(QString name)
{
	name.replace(QRegularExpression(R"([^\w \-\.])"), "_");
	name = name.trimmed().left(60);
	return name.isEmpty() ? QString("Untitled") : name;
}

QString cleanName(const QString& name)
{
	const QString clean = name.simplified().left(64);
	return clean.isEmpty() ? QString("Someone") : clean;
}

// The address others can reach this machine at: its first address that is not its own loopback.
QString ownHost()
{
	const QString named = qEnvironmentVariable("LMMS_SESSION_HOST");
	if (!named.isEmpty()) { return named; }
	for (const QHostAddress& address : QNetworkInterface::allAddresses())
	{
		if (address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback()) { return address.toString(); }
	}
	return "127.0.0.1";
}

} // namespace

AideSession::AideSession(QObject* parent) :
	QObject(parent)
{
	m_timer.setInterval(TickMs);
	connect(&m_timer, &QTimer::timeout, this, &AideSession::tick);
}

AideSession::~AideSession()
{
	// Nobody is told as this goes: the sockets close with it.
	disconnect(this, nullptr, nullptr, nullptr);
	if (m_socket) { m_socket->disconnect(this); }
	for (QWebSocket* guest : m_links) { guest->disconnect(this); }
	if (m_relay) { m_relay->disconnect(this); }
}

QString AideSession::name() const
{
	const QString named = qEnvironmentVariable("LMMS_SESSION_NAME");
	if (!named.isEmpty()) { return cleanName(named); }
	const QString kept = ConfigManager::inst()->value("session", "name");
	if (!kept.isEmpty()) { return cleanName(kept); }
	return cleanName(qEnvironmentVariable("USER", qEnvironmentVariable("USERNAME")));
}

void AideSession::setName(const QString& name)
{
	ConfigManager::inst()->setValue("session", "name", cleanName(name));
	emit changed();
}

QString AideSession::status() const
{
	switch (m_mode)
	{
	case Mode::Private:
		return tr("Private: only you and your cogent work on this song.");
	case Mode::Public:
		return (m_code.isEmpty() ? tr("Public as \"%1\" at %2.").arg(m_title, m_address)
				: tr("Public as \"%1\". Code %2, or %3.").arg(m_title, m_code, m_address))
			+ " " + tr("%n in the session.", nullptr, m_members.size()) + " " + tr("Revision %1.").arg(m_revision);
	case Mode::Joining:
		return tr("Joining %1...").arg(m_address);
	case Mode::Joined:
		return tr("In %1's session \"%2\". %n in the session.", nullptr, m_members.size()).arg(m_owner, m_title)
			+ " " + tr("Revision %1.").arg(m_revision);
	}
	return {};
}

QJsonObject AideSession::describe() const
{
	static const char* const modes[] = {"private", "public", "joining", "joined"};
	QJsonObject described{{"mode", modes[static_cast<int>(m_mode)]}, {"you", name()}};
	if (m_mode == Mode::Private) { return described; }
	described.insert("title", m_title);
	described.insert("address", m_address);
	if (!m_code.isEmpty()) { described.insert("code", m_code); }
	described.insert("owner", m_owner);
	described.insert("revision", m_revision);
	if (!m_changedBy.isEmpty()) { described.insert("changed_by", m_changedBy); }
	described.insert("members", m_members);
	return described;
}

void AideSession::touch()
{
	m_sinceEdit.restart();
	// An edit right after a load is an edit, not the load settling.
	m_settle = false;
}

// ---- The song ----

QString AideSession::projectXml(bool withIds)
{
	const QString path = m_folder.filePath("local.mmp");
	QFile file(path);
	// Writing the song is no edit, though LMMS notes one for a track's MIDI port each time it writes it.
	ProjectJournal* journal = Engine::projectJournal();
	const bool journalling = journal->isJournalling();
	journal->setJournalling(false);
	DataFile::s_keepIds = withIds;
	const bool saved = Engine::getSong()->saveProjectFile(path);
	DataFile::s_keepIds = false;
	journal->setJournalling(journalling);
	if (!saved || !file.open(QIODevice::ReadOnly)) { return {}; }
	return QString::fromUtf8(file.readAll());
}

bool AideSession::loadProjectXml(const QString& xml, const QString& fileName)
{
	if (!isProject(xml)) { return false; }
	// A copy: the name given may be the song's own, which the load changes on its way.
	const QString name = fileName;
	const QString path = m_folder.filePath("session.mmp");
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(xml.toUtf8()) < 0) { return false; }
	file.close();
	Song* song = Engine::getSong();
	// A song that was playing plays on from where it was.
	const bool playing = song->isPlaying() && song->playMode() == Song::PlayMode::Song;
	const auto ticks = song->getPlayPos(Song::PlayMode::Song).getTicks();
	// What the project says the ids are, they are; a knob gets back the id it had at its place.
	const auto ids = idsByPlace();
	JournallingObject::s_restoreIds = true;
	song->loadUnsavedProject(path, name);
	JournallingObject::s_restoreIds = false;
	giveIdsBack(ids);
	if (playing)
	{
		song->playSong();
		song->setPlayPos(ticks, Song::PlayMode::Song);
	}
	m_sinceEdit.restart();
	return true;
}

// The song as this copy has it, without its windows' places.
bool AideSession::readLocal(QString& content)
{
	const QString xml = projectXml(true);
	if (xml.isEmpty()) { return false; }
	m_localXml = xml;
	content = withoutPlaces(xml);
	m_sinceLook.restart();
	return true;
}

// Loads the session's song in place of what is here. What this copy then reads of it is what it compares with.
bool AideSession::replaceSong(const QString& content)
{
	if (!isProject(content)) { return false; }
	// The windows stay where they are now.
	QString mine;
	readLocal(mine);
	const QString file = m_joinFile.isEmpty() ? Engine::getSong()->projectFileName() : m_joinFile;
	m_joinFile.clear();
	if (!loadProjectXml(withPlacesOf(content, m_localXml), file)) { return false; }
	m_ahead.clear();
	rebase();
	if (m_synced.isEmpty()) { m_synced = m_seen = content; }
	return true;
}

// What this copy reads of the song now is what the session has: later readings are compared with it.
void AideSession::rebase()
{
	m_synced.clear();
	readLocal(m_synced);
	m_seen = m_synced;
	// What a load leaves to settle is not an edit.
	m_settle = true;
	m_wasPlaying = false;
	m_edits = Engine::projectJournal()->editCount();
}

/*! Takes these parts of `content` into the song here, and leaves the rest of the song as it is: nothing is
 *  loaded again, so what is open stays open, the undo history stays, and what was changed here in other
 *  parts stays. False, with nothing changed, when it cannot be done part by part: the song is then loaded
 *  whole. A part is restored as an undo restores it. */
bool AideSession::applyParts(const QString& content, const QSet<QString>& parts)
{
	if (parts.contains("*") || parts.contains("rest")) { return false; }
	const Parts given = partsOf(content);
	if (!given.ok) { return false; }
	Song* song = Engine::getSong();
	ProjectJournal* journal = Engine::projectJournal();
	const auto here = [journal, song](const QString& id) {
		auto* track = dynamic_cast<Track*>(journal->journallingObject(static_cast<jo_id_t>(id.toInt())));
		return track && track->trackContainer() == song ? track : nullptr;
	};
	// A track that holds the patterns' own tracks is restored with the whole song.
	const auto plain = [](const QDomElement& track) { return track.elementsByTagName("trackcontainer").isEmpty(); };

	// First what is to be done, and whether all of it can be: nothing is changed before that is known.
	QList<Track*> removed;
	QStringList added;
	if (parts.contains("order"))
	{
		QStringList kept;
		for (Track* track : song->tracks())
		{
			const QString id = QString::number(track->id());
			if (given.tracks.contains(id)) { kept.append(id); }
			else if (track->type() == Track::Type::Pattern) { return false; }
			else { removed.append(track); }
		}
		// Tracks that went, and new ones at the end. Tracks that changed places are for a whole load.
		if (given.order.mid(0, kept.size()) != kept) { return false; }
		added = given.order.mid(kept.size());
		for (const QString& id : added)
		{
			if (journal->journallingObject(static_cast<jo_id_t>(id.toInt())) || !plain(given.tracks.value(id))) { return false; }
		}
	}
	QList<QPair<Track*, QDomElement>> restored;
	for (const QString& part : parts)
	{
		if (!part.startsWith("track:")) { continue; }
		const QString id = part.mid(6);
		if (added.contains(id) || !given.tracks.contains(id)) { continue; }
		Track* track = here(id);
		if (!track || !plain(given.tracks.value(id))) { return false; }
		restored.append({track, given.tracks.value(id)});
	}

	const auto ids = idsByPlace();
	const bool journalling = journal->isJournalling();
	// None of this is an edit of the person's here, and none of it is theirs to undo.
	journal->setJournalling(false);
	JournallingObject::s_restoreIds = true;
	if (parts.contains("mixer") && !given.mixer.isNull())
	{
		Engine::mixer()->restoreState(given.mixer);
		if (gui::getGUI() && gui::getGUI()->mixerView()) { gui::getGUI()->mixerView()->refreshDisplay(); }
	}
	if (parts.contains("head")) { song->loadHead(given.head); }
	for (Track* track : removed) { aideRemoveTrack(track); }
	for (const auto& [track, state] : restored) { track->restoreState(state); }
	for (const QString& id : added) { Track::create(given.tracks.value(id), song); }
	AutomationClip::resolveAllIDs();
	JournallingObject::s_restoreIds = false;
	journal->setJournalling(journalling);
	giveIdsBack(ids);
	song->setModified();
	return true;
}

// Nothing is read or loaded while LMMS loads, renders or acts for the cogent, or while the person holds
// something with the mouse: what they hold would be taken from under their hand.
bool AideSession::idle() const
{
	const Song* song = Engine::getSong();
	if (!song || song->isLoadingProject() || song->isExporting()) { return false; }
	if (m_busy && m_busy()) { return false; }
	if (qobject_cast<QGuiApplication*>(QCoreApplication::instance()) && QGuiApplication::mouseButtons() != Qt::NoButton) { return false; }
	return true;
}

void AideSession::tick()
{
	if ((m_mode != Mode::Public && m_mode != Mode::Joined) || !idle()) { return; }

	// A guest loads the newest song the owner sent. What was changed here and not yet taken is lost.
	if (m_mode == Mode::Joined && m_arrivedRevision >= 0)
	{
		const QString content = m_arrived;
		const int revision = m_arrivedRevision;
		const QSet<QString> parts = m_arrivedParts;
		const bool whole = m_arrivedWhole;
		m_arrived.clear();
		m_arrivedRevision = -1;
		m_arrivedParts.clear();
		m_arrivedWhole = false;
		// Part by part where that can be: what was changed here in other parts stays, and is proposed next.
		QString mine;
		QSet<QString> here;
		if (!whole && !m_synced.isEmpty() && readLocal(mine)) { here = changedParts(m_synced, mine); }
		bool taken = false;
		if (!whole && !m_synced.isEmpty() && !here.contains("*") && applyParts(content, parts))
		{
			taken = true;
			rebase();
			m_ahead += here - parts;
		}
		else { taken = replaceSong(content); }
		if (taken)
		{
			m_tookSince = true;
			m_loaded = content;
			m_revision = revision;
			m_changedBy = m_arrivedBy;
			emit songReplaced(revision);
			emit changed();
		}
		if (m_forkOnly)
		{
			// The song was all this copy came for.
			const bool publishIt = m_thenPublish;
			const QString title = m_title;
			leave();
			if (publishIt)
			{
				QString why;
				if (!publish(title, &why)) { emit failed(why); }
			}
		}
		return;
	}

	// Has the song been changed here? The journal says when someone edits, and for a while after that the
	// song is read each tick. It is also read now and then without that, for what the journal does not see.
	// While the song plays, automation moves its controls, which is no edit.
	const Song* song = Engine::getSong();
	const int edits = Engine::projectJournal()->editCount();
	if (edits != m_edits)
	{
		m_edits = edits;
		touch();
	}
	const bool hot = m_sinceEdit.isValid() && m_sinceEdit.elapsed() < HotMs;
	const bool playing = song->isPlaying();
	bool look = hot || m_settle;
	if (playing) { m_wasPlaying = true; }
	else if (m_wasPlaying && !hot)
	{
		// Where playback left the controls is how the song is now.
		m_wasPlaying = false;
		m_settle = true;
		look = true;
	}
	else if (!m_sinceLook.isValid() || m_sinceLook.elapsed() > SweepMs) { look = true; }

	QString content;
	if (look && readLocal(content))
	{
		if (m_settle)
		{
			m_settle = false;
			m_synced = m_seen = content;
		}
		else if (content != m_synced || !m_ahead.isEmpty())
		{
			// Sent once it rests: a knob that is still turning is sent when it stops. A song that plays
			// does not rest.
			if (content == m_seen || playing)
			{
				if (m_mode == Mode::Public) { newRevision(content, name()); }
				else if (!m_waiting)
				{
					const QSet<QString> parts = changedParts(m_synced, content) + m_ahead;
					m_ahead.clear();
					m_proposed = content;
					m_waiting = true;
					m_tookSince = false;
					sendTo(m_socket, {{"type", "propose"}, {"base", m_revision}, {"project", packed(content)},
						{"parts", partList(parts)}});
				}
			}
			else { m_sinceEdit.restart(); }
		}
		m_seen = content;
	}

	// The owner takes what the guests proposed, one at a time, in the order it came.
	while (m_mode == Mode::Public && !m_proposals.isEmpty()) { take(m_proposals.takeFirst()); }
}

// The owner's copy has a new song: everyone else gets it, and is told which parts of it are new.
void AideSession::newRevision(const QString& content, const QString& by)
{
	const QSet<QString> parts = changedParts(m_synced, content);
	++m_revision;
	m_changes.insert(m_revision, parts);
	m_changes.remove(m_revision - RevisionsKept);
	m_synced = content;
	m_changedBy = by;
	toAll({{"type", "state"}, {"rev", m_revision}, {"project", packed(content)}, {"by", by}, {"parts", partList(parts)}});
	emit changed();
}

void AideSession::take(const Proposal& proposal)
{
	if (!m_guests.contains(proposal.from)) { return; }
	// What the owner changed and has not sent yet goes first, so it stands.
	QString mine;
	if (!m_settle && readLocal(mine) && mine != m_synced) { newRevision(mine, name()); }
	const auto refuse = [this, &proposal](const QString& why) {
		sendGuest(proposal.from, {{"type", "rejected"}, {"rev", m_revision}, {"project", packed(m_synced)},
			{"by", m_changedBy}, {"why", why}});
	};
	QSet<QString> parts = proposal.parts;
	const bool whole = parts.isEmpty() || parts.contains("*");
	const bool current = proposal.base == m_revision;
	if (!current)
	{
		// From an older revision: it stands if nobody has changed the same parts of the song since.
		if (whole) { return refuse("The song was changed by someone else first."); }
		for (int revision = proposal.base + 1; revision <= m_revision; ++revision)
		{
			const auto since = m_changes.constFind(revision);
			if (since == m_changes.constEnd() || since->contains("*") || since->intersects(parts))
			{
				return refuse("The same part of the song was changed by someone else first.");
			}
		}
	}
	if (!whole && applyParts(proposal.content, parts)) { rebase(); }
	else if (!current) { return refuse("The song was changed by someone else first."); }
	else if (replaceSong(proposal.content)) { parts = {"*"}; }
	else { return refuse("That is not a project LMMS can load."); }
	++m_revision;
	m_changes.insert(m_revision, parts);
	m_changes.remove(m_revision - RevisionsKept);
	m_changedBy = m_guests.value(proposal.from).value("name").toString();
	const QJsonObject state{{"type", "state"}, {"rev", m_revision}, {"project", packed(m_synced)}, {"by", m_changedBy},
		{"parts", partList(parts)}};
	// The proposer has its own change already. If the song had moved on, it was sent the rest before this.
	sendGuest(proposal.from, {{"type", "accepted"}, {"rev", m_revision}});
	toAll(state, proposal.from);
	emit songReplaced(m_revision);
	emit changed();
}

// ---- The owner's side ----

bool AideSession::publish(const QString& title, QString* why, bool listed)
{
	const auto fail = [why](const QString& reason) {
		if (why) { *why = reason; }
		return false;
	};
	if (m_mode != Mode::Private) { return fail(tr("This copy is in a session already.")); }
	Song* song = Engine::getSong();
	// The person's own file first, as the song is now. The session then works on a copy of it.
	const QString own = song->projectFileName();
	if (!own.isEmpty() && !song->guiSaveProject())
	{
		return fail(tr("The project could not be saved to %1.").arg(own));
	}
	m_id = QUuid::createUuid().toString(QUuid::Id128).left(8);
	m_title = !title.trimmed().isEmpty() ? title.trimmed().left(64)
		: own.isEmpty() ? tr("Untitled") : QFileInfo(own).completeBaseName();
	const QDir folder(sessionsFolder());
	const QString fork = folder.filePath(QString("%1-%2.mmpz").arg(fileSafe(m_title), m_id));
	if (!folder.mkpath(".") || !song->guiSaveProjectAs(fork))
	{
		return fail(tr("The session's copy of the project could not be saved to %1.").arg(fork));
	}

	m_server = new QWebSocketServer("lmms-session", QWebSocketServer::NonSecureMode, this);
	bool named = false;
	const int port = qEnvironmentVariableIntValue("LMMS_SESSION_PORT", &named);
	if (!m_server->listen(QHostAddress::Any, named ? port : DefaultPort) && !m_server->listen(QHostAddress::Any, 0))
	{
		const QString error = m_server->errorString();
		delete m_server;
		m_server = nullptr;
		return fail(tr("LMMS could not listen for others: %1").arg(error));
	}
	connect(m_server, &QWebSocketServer::newConnection, this, [this] {
		while (QWebSocket* socket = m_server->nextPendingConnection()) { accepted(socket); }
	});

	m_mode = Mode::Public;
	// The address carries a key, so that knowing the machine and the port is not enough to get in.
	m_key = QUuid::createUuid().toString(QUuid::Id128).left(12);
	m_address = QString("ws://%1:%2/?key=%3").arg(ownHost()).arg(m_server->serverPort()).arg(m_key);
	m_listed = listed;
	m_me = "owner";
	m_owner = name();
	m_changedBy = m_owner;
	m_revision = 1;
	m_members = {QJsonObject{{"id", m_me}, {"name", m_owner}, {"owner", true}}};
	readLocal(m_synced);
	m_seen = m_synced;
	m_settle = false;
	m_edits = Engine::projectJournal()->editCount();
	m_timer.start();
	hostOnRelay();
	emit changed();
	return true;
}

// The session gets a room on the relay, if there is one: a code to join it by, a place in the list if it
// is listed, and a way in for guests who cannot reach this machine. Without a relay the address is the way in.
void AideSession::hostOnRelay()
{
	const QString where = relay();
	if (where.isEmpty()) { return; }
	m_relay = new QWebSocket("lmms", QWebSocketProtocol::VersionLatest, this);
	QWebSocket* socket = m_relay;
	connect(socket, &QWebSocket::connected, this, [this, socket] {
		sendTo(socket, {{"type", "host"}, {"title", m_title}, {"owner", m_owner}, {"public", m_listed}});
	});
	connect(socket, &QWebSocket::textMessageReceived, this, [this, socket](const QString& text) {
		if (socket == m_relay) { fromRelay(QJsonDocument::fromJson(text.toUtf8()).object()); }
	});
	connect(socket, &QWebSocket::disconnected, this, [this, socket] {
		if (socket != m_relay) { return; }
		// The relay is gone, and with it the guests that came through it. The session goes on at its address.
		m_relay = nullptr;
		socket->deleteLater();
		m_code.clear();
		for (const QString& link : m_guests.keys())
		{
			if (link.startsWith('r')) { guestLeft(link); }
		}
		emit failed(tr("The relay at %1 is not there: the session can be joined at its address only.").arg(relay()));
		emit changed();
	});
	socket->open(QUrl(where));
}

void AideSession::fromRelay(const QJsonObject& frame)
{
	const QString type = frame.value("type").toString();
	if (type == "hosted")
	{
		m_code = frame.value("code").toString();
		emit changed();
	}
	else if (type == "from") { fromGuest("r" + frame.value("peer").toString(), frame.value("frame").toObject()); }
	else if (type == "peer_left") { guestLeft("r" + frame.value("peer").toString()); }
}

void AideSession::sendGuest(const QString& link, const QJsonObject& frame)
{
	if (link.startsWith('r')) { sendTo(m_relay, {{"type", "to"}, {"peer", link.mid(1)}, {"frame", frame}}); }
	else { sendTo(m_links.value(link), frame); }
}

void AideSession::makePrivate()
{
	if (m_mode != Mode::Public) { return; }
	toAll({{"type", "closed"}, {"why", tr("%1 made the session private.").arg(m_owner)}});
	reset(Mode::Private);
}

void AideSession::accepted(QWebSocket* socket)
{
	socket->setParent(this);
	// Only one who was given the address, with its key.
	if (QUrlQuery(socket->requestUrl()).queryItemValue("key") != m_key)
	{
		connect(socket, &QWebSocket::disconnected, socket, &QObject::deleteLater);
		socket->close(QWebSocketProtocol::CloseCodePolicyViolated, "This address lacks the session's key.");
		return;
	}
	const QString link = QString("d%1").arg(++m_linkCount);
	m_links.insert(link, socket);
	connect(socket, &QWebSocket::textMessageReceived, this, [this, link](const QString& text) {
		fromGuest(link, QJsonDocument::fromJson(text.toUtf8()).object());
	});
	connect(socket, &QWebSocket::disconnected, this, [this, link, socket] {
		m_links.remove(link);
		socket->deleteLater();
		guestLeft(link);
	});
}

void AideSession::fromGuest(const QString& link, const QJsonObject& frame)
{
	const QString type = frame.value("type").toString();
	if (type == "join")
	{
		if (m_guests.contains(link)) { return; }
		const QString id = QString("guest%1").arg(++m_guestCount);
		const QString who = cleanName(frame.value("name").toString());
		// One who only takes the song is given it and is no member.
		const bool fetch = frame.value("fetch").toBool();
		if (!fetch)
		{
			m_guests.insert(link, QJsonObject{{"id", id}, {"name", who}});
			m_members.append(QJsonObject{{"id", id}, {"name", who}, {"owner", false}});
		}
		sendGuest(link, {{"type", "welcome"}, {"you", id}, {"rev", m_revision}, {"project", packed(m_synced)},
			{"by", m_changedBy}, {"session", QJsonObject{{"id", m_id}, {"title", m_title}, {"owner", m_owner}}},
			{"members", m_members}, {"chat", m_messages}});
		if (fetch) { return; }
		tellMembers();
		addMessage(stamped({}, {}, "session", tr("%1 joined.").arg(who)));
		return;
	}
	const auto guest = m_guests.constFind(link);
	if (guest == m_guests.constEnd()) { return; }
	if (type == "propose")
	{
		m_proposals.append({link, frame.value("base").toInt(), unpacked(frame.value("project").toString()),
			partsIn(frame.value("parts"))});
	}
	else if (type == "say")
	{
		const QString text = frame.value("text").toString().left(TextLimit);
		if (text.trimmed().isEmpty()) { return; }
		addMessage(stamped(guest->value("name").toString(), guest->value("id").toString(),
			frame.value("kind").toString() == "cogent" ? "cogent" : "person", text));
	}
}

void AideSession::guestLeft(const QString& link)
{
	const auto guest = m_guests.constFind(link);
	if (guest == m_guests.constEnd()) { return; }
	const QString id = guest->value("id").toString();
	const QString who = guest->value("name").toString();
	m_guests.erase(guest);
	for (qsizetype index = 0; index < m_members.size(); ++index)
	{
		if (m_members.at(index).toObject().value("id") == id) { m_members.removeAt(index); break; }
	}
	tellMembers();
	addMessage(stamped({}, {}, "session", tr("%1 left.").arg(who)));
}

void AideSession::tellMembers()
{
	toAll({{"type", "members"}, {"members", m_members}});
	sendTo(m_relay, {{"type", "update"}, {"members", static_cast<int>(m_members.size())}});
	emit changed();
}

void AideSession::toAll(const QJsonObject& frame, const QString& except)
{
	for (auto guest = m_guests.constBegin(); guest != m_guests.constEnd(); ++guest)
	{
		if (guest.key() != except) { sendGuest(guest.key(), frame); }
	}
}

// ---- The relay ----

QString AideSession::relay() const
{
	QString where = qEnvironmentVariable("LMMS_SESSION_RELAY");
	if (where.isEmpty()) { where = ConfigManager::inst()->value("session", "relay"); }
	where = where.trimmed();
	if (!where.isEmpty() && !where.contains("://")) { where.prepend("ws://"); }
	return where;
}

void AideSession::setRelay(const QString& relay)
{
	ConfigManager::inst()->setValue("session", "relay", relay.trimmed());
	emit changed();
}

void AideSession::browse()
{
	const QString where = relay();
	if (where.isEmpty())
	{
		m_sessions = {};
		emit listed();
		return;
	}
	auto* socket = new QWebSocket("lmms", QWebSocketProtocol::VersionLatest, this);
	connect(socket, &QWebSocket::connected, socket, [socket] { sendTo(socket, {{"type", "list"}}); });
	connect(socket, &QWebSocket::textMessageReceived, this, [this, socket](const QString& text) {
		const QJsonObject frame = QJsonDocument::fromJson(text.toUtf8()).object();
		if (frame.value("type").toString() != "sessions") { return; }
		m_sessions = frame.value("sessions").toArray();
		emit listed();
		socket->close();
	});
	connect(socket, &QWebSocket::disconnected, socket, &QObject::deleteLater);
	socket->open(QUrl(where));
}

// ---- The chat ----

// A message as the owner files it: `member` is who of the session wrote it.
QJsonObject AideSession::stamped(const QString& from, const QString& member, const QString& kind, const QString& text)
{
	QJsonObject message{{"seq", ++m_seq}, {"kind", kind}, {"text", text},
		{"at", QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}};
	if (!from.isEmpty()) { message.insert("from", from); }
	if (!member.isEmpty()) { message.insert("member", member); }
	return message;
}

// A message joins the chat here. The owner passes it on.
void AideSession::addMessage(const QJsonObject& message)
{
	if (m_mode == Mode::Public) { toAll({{"type", "chat"}, {"message", message}}); }
	QJsonObject mine = message;
	mine.insert("yours", message.value("member").toString() == m_me);
	m_messages.append(mine);
	while (m_messages.size() > MessagesKept) { m_messages.removeFirst(); }
	emit messageAdded(mine);
	emit changed();
}

bool AideSession::say(const QString& text, const QString& kind)
{
	const QString said = text.left(TextLimit);
	if (said.trimmed().isEmpty()) { return false; }
	if (m_mode == Mode::Public)
	{
		addMessage(stamped(m_owner, m_me, kind == "cogent" ? "cogent" : "person", said));
		return true;
	}
	if (m_mode != Mode::Joined) { return false; }
	sendTo(m_socket, {{"type", "say"}, {"text", said}, {"kind", kind}});
	return true;
}

// ---- The guest's side ----

void AideSession::join(const QString& address, bool forkOnly, bool thenPublish)
{
	if (m_mode != Mode::Private)
	{
		emit failed(tr("This copy is in a session already. Leave it first."));
		return;
	}
	QString where = address.trimmed();
	// A code is looked up on the relay, which then carries the frames. Anything else is the owner's address.
	static const QRegularExpression code("^[A-Za-z0-9]{6}$");
	const bool byCode = code.match(where).hasMatch();
	if (byCode && relay().isEmpty())
	{
		emit failed(tr("%1 is a session's code, and no relay is set to look it up on.").arg(where));
		return;
	}
	if (!byCode && !where.contains("://")) { where.prepend("ws://"); }
	const QUrl url(byCode ? relay() : where);
	if (!url.isValid() || url.host().isEmpty())
	{
		emit failed(tr("%1 is not the address of a session.").arg(address));
		return;
	}
	m_mode = Mode::Joining;
	m_viaCode = byCode ? where.toUpper() : QString();
	m_address = byCode ? m_viaCode : url.toString();
	m_forkOnly = forkOnly;
	m_thenPublish = thenPublish;
	m_socket = new QWebSocket("lmms", QWebSocketProtocol::VersionLatest, this);
	QWebSocket* socket = m_socket;
	const auto sayWho = [this, socket] {
		QJsonObject frame{{"type", "join"}, {"name", name()}};
		if (m_forkOnly) { frame.insert("fetch", true); }
		sendTo(socket, frame);
	};
	connect(socket, &QWebSocket::connected, this, [this, socket, sayWho] {
		if (m_viaCode.isEmpty()) { sayWho(); }
		else { sendTo(socket, {{"type", "enter"}, {"code", m_viaCode}}); }
	});
	connect(socket, &QWebSocket::textMessageReceived, this, [this, socket, sayWho](const QString& text) {
		if (socket != m_socket) { return; }
		const QJsonObject frame = QJsonDocument::fromJson(text.toUtf8()).object();
		// The relay's two answers to a code. Everything after `entered` is the owner's.
		if (m_mode == Mode::Joining && frame.value("type") == "entered") { sayWho(); }
		else if (m_mode == Mode::Joining && frame.value("type") == "no_session")
		{
			m_ended = tr("There is no session with the code %1.").arg(m_viaCode);
			socket->close();
		}
		else { fromOwner(frame); }
	});
	connect(socket, &QWebSocket::disconnected, this, [this, socket] {
		if (socket != m_socket) { return; }
		// The owner is gone, or was never there. The song stays as it is here.
		const QString why = !m_ended.isEmpty() ? m_ended
			: m_mode == Mode::Joining ? tr("There is no session at %1.").arg(m_address)
			: m_ended.isEmpty() ? tr("The session ended: its owner is not there any more.") : m_ended;
		reset(Mode::Private);
		emit failed(why);
	});
	m_socket->open(url);
	emit changed();
}

void AideSession::leave()
{
	if (m_mode != Mode::Joining && m_mode != Mode::Joined) { return; }
	reset(Mode::Private);
}

void AideSession::fromOwner(const QJsonObject& frame)
{
	const QString type = frame.value("type").toString();
	if (type == "welcome" && m_mode == Mode::Joining)
	{
		const QJsonObject session = frame.value("session").toObject();
		m_mode = Mode::Joined;
		m_me = frame.value("you").toString();
		m_id = session.value("id").toString();
		m_title = session.value("title").toString();
		m_owner = session.value("owner").toString();
		m_members = frame.value("members").toArray();
		m_messages = {};
		for (const auto& message : frame.value("chat").toArray())
		{
			QJsonObject each = message.toObject();
			each.insert("yours", false);
			m_messages.append(each);
		}
		// The song is a new one here, under a name of its own: the project that was open keeps its file.
		const QDir folder(sessionsFolder());
		folder.mkpath(".");
		m_joinFile = folder.filePath(QString("%1-%2-%3.mmpz").arg(fileSafe(m_title), m_id,
			QUuid::createUuid().toString(QUuid::Id128).left(4)));
		m_arrived = unpacked(frame.value("project").toString());
		m_arrivedRevision = frame.value("rev").toInt();
		m_arrivedBy = frame.value("by").toString();
		m_arrivedWhole = true;
		m_arrivedParts.clear();
		m_synced.clear();
		m_ahead.clear();
		m_waiting = false;
		m_timer.start();
		emit changed();
		// Now, when nothing stands in the way.
		tick();
		return;
	}
	if (m_mode != Mode::Joined) { return; }
	if (type == "state" || type == "rejected")
	{
		const int revision = frame.value("rev").toInt();
		if (type == "rejected") { m_waiting = false; }
		const QString content = unpacked(frame.value("project").toString());
		// A song this copy has, or has waiting, is not loaded twice.
		if (revision == m_arrivedRevision || (revision == m_revision && m_arrivedRevision < 0 && content == m_loaded)) { return; }
		// Told which parts are new, this copy takes those in. A song that was refused is loaded whole: what
		// was changed here is to go.
		const QSet<QString> parts = partsIn(frame.value("parts"));
		if (type == "rejected" || parts.isEmpty() || parts.contains("*")) { m_arrivedWhole = true; }
		m_arrivedParts += parts;
		m_arrived = content;
		m_arrivedRevision = revision;
		m_arrivedBy = frame.value("by").toString();
	}
	else if (type == "accepted")
	{
		m_waiting = false;
		m_revision = frame.value("rev").toInt();
		// What was proposed is the session's now. If a song was taken in meanwhile, this copy's reading is
		// newer than what it proposed, and the parts it proposed are proposed once more.
		if (!m_tookSince) { m_synced = m_proposed; }
		m_changedBy = name();
		emit changed();
	}
	else if (type == "chat")
	{
		QJsonObject message = frame.value("message").toObject();
		message.insert("yours", message.value("member").toString() == m_me);
		m_messages.append(message);
		while (m_messages.size() > MessagesKept) { m_messages.removeFirst(); }
		emit messageAdded(message);
		emit changed();
	}
	else if (type == "members")
	{
		m_members = frame.value("members").toArray();
		emit changed();
	}
	else if (type == "closed") { m_ended = frame.value("why").toString(); }
}

// Out of whatever session this was in. The song stays.
void AideSession::reset(Mode mode)
{
	m_timer.stop();
	if (m_socket)
	{
		QWebSocket* socket = m_socket;
		m_socket = nullptr;
		socket->disconnect(this);
		socket->close();
		socket->deleteLater();
	}
	const auto links = m_links.values();
	m_links.clear();
	m_guests.clear();
	for (QWebSocket* guest : links)
	{
		guest->disconnect(this);
		guest->close();
		guest->deleteLater();
	}
	if (m_relay)
	{
		QWebSocket* relay = m_relay;
		m_relay = nullptr;
		relay->disconnect(this);
		relay->close();
		relay->deleteLater();
	}
	m_code.clear();
	m_key.clear();
	m_viaCode.clear();
	m_linkCount = 0;
	if (m_server)
	{
		m_server->close();
		m_server->deleteLater();
		m_server = nullptr;
	}
	m_mode = mode;
	m_title.clear();
	m_address.clear();
	m_id.clear();
	m_owner.clear();
	m_changedBy.clear();
	m_me.clear();
	m_ended.clear();
	m_joinFile.clear();
	m_revision = 0;
	m_members = {};
	m_messages = {};
	m_seq = 0;
	m_guestCount = 0;
	m_proposals.clear();
	m_arrived.clear();
	m_arrivedParts.clear();
	m_arrivedWhole = false;
	m_ahead.clear();
	m_changes.clear();
	m_synced.clear();
	m_loaded.clear();
	m_arrivedRevision = -1;
	m_waiting = false;
	m_forkOnly = m_thenPublish = false;
	emit changed();
}

// ---- What the cogent has of it ----

void registerAideSession(AideSurface& surface, AideSession& session)
{
	using softmax::aide::Aide;
	Aide* aide = surface.aide();
	session.setBusy([&surface] { return surface.reading() || surface.cogentActing(); });
	QObject::connect(&surface, &AideSurface::changed, &session, &AideSession::touch);
	QObject::connect(&surface, &AideSurface::moved, &session, &AideSession::touch);

	surface.addSensor("session",
		"Who works on this song. `mode` is `private` (only your user and you), `public` (your user owns a session "
		"that others have joined or can join at `address`, or by `code` when a relay carries it) or `joined` (you "
		"are both in someone else's session). "
		"In a session, `members` are the people in it, each with a cogent of their own in their own copy of LMMS; "
		"`revision` counts the changes to the song and `changed_by` is who made the newest. Everyone has the whole "
		"song. When someone else changes it, that part of the song changes here, and the ids you know still "
		"hold: a track is the same track in every copy. Read `project` again to see what they did. Two who "
		"change different parts of the song at once (one track and another, a track and the tempo, the mixer) "
		"both keep their change. When two change the same part at once, the owner's change stands, or else the "
		"one that reached the owner first, and the other is lost. Only the user makes a session public, joins "
		"one or leaves it.",
		AideSubscribe::state(250, [&session] { return QJsonValue(session.describe()); }));
	QObject::connect(&session, &AideSession::changed, aide, [aide] { aide->sensorChanged("session"); });

	surface.addSensor("session_chat",
		"The session's chat, which every person and every cogent in the session reads and writes: each message as "
		"`{seq, from, kind, text, at, yours}`, where `kind` is `person`, `cogent` (the cogent of `from`) or "
		"`session` (someone joined or left) and `yours` marks what your user or you wrote. It is not the chat "
		"between your user and you. Pulled, it is the messages so far, or those after `after_seq`.",
		AideSubscribe::events(250),
		{{"after_seq", QJsonObject{{"type", "integer"}, {"minimum", 0}, {"optional", true},
			{"description", "Only the messages after this one."}}}},
		[&session](const QJsonObject& args, AideReply reply) {
			QJsonArray later;
			for (const auto& message : session.messages())
			{
				if (message.toObject().value("seq").toInt() > args.value("after_seq").toInt()) { later.append(message); }
			}
			reply(AideResult(QJsonObject{{"messages", later}}));
		});
	QObject::connect(&session, &AideSession::messageAdded, aide,
		[aide](const QJsonObject& message) { aide->sensorEvent("session_chat", message); });

	surface.addActuator("session_say",
		"Says something in the session's chat, as your user's cogent. Say there what you are about to try in the "
		"song before you change it, and ask the others what they think of it: they hear the same song.",
		{{"text", QJsonObject{{"type", "string"}, {"description", "What to say, as plain text."}}}},
		[&session](const QJsonObject& args) {
			const QString text = args.value("text").toString();
			if (text.trimmed().isEmpty()) { return aideInvalid("`text` is what to say."); }
			if (!session.say(text, "cogent")) { return aideFailed("This song is in no session: there is nobody to say it to."); }
			return AideResult();
		});

	surface.addSensor("project_file",
		"The whole project as a file, for you to keep in your own workspace: save `base64`, decoded, under `name` "
		"and it is a project file LMMS opens. `format` is `mmpz` (compressed, the default) or `mmp` (the XML as "
		"text in `xml`, which you can read and compare). Give a file back with `load_project_file`.",
		{},
		{{"format", QJsonObject{{"type", "string"}, {"enum", QJsonArray{"mmpz", "mmp"}}, {"optional", true},
			{"description", "`mmpz` unless said."}}}},
		[&session](const QJsonObject& args, AideReply reply) {
			const QString format = args.value("format").toString("mmpz");
			if (format != "mmpz" && format != "mmp") { return reply(aideInvalid("`format` is `mmpz` or `mmp`.")); }
			const QString xml = session.projectXml();
			if (xml.isEmpty()) { return reply(aideFailed("The project could not be written.")); }
			const QString file = Engine::getSong()->projectFileName();
			const QString base = file.isEmpty() ? QString("untitled") : QFileInfo(file).completeBaseName();
			QJsonObject value{{"name", base + "." + format}, {"format", format}, {"bytes", xml.toUtf8().size()}};
			if (format == "mmp") { value.insert("xml", xml); }
			else
			{
				const QByteArray bytes = qCompress(xml.toUtf8());
				value.insert("bytes", bytes.size());
				value.insert("base64", QString::fromLatin1(bytes.toBase64()));
			}
			reply(AideResult(value));
		});

	surface.addActuator("load_project_file",
		"Replaces the project with a project file you hold: `base64` of an .mmpz or .mmp file, or `xml`, the text "
		"of an .mmp. The project keeps the file name it has. In a session this changes the song for everyone. "
		"Outside one it is refused while the project has unsaved changes, unless `discard_changes` is true: ask "
		"the user first.",
		{{"base64", QJsonObject{{"type", "string"}, {"optional", true}, {"description", "The file's bytes, base64."}}},
			{"xml", QJsonObject{{"type", "string"}, {"optional", true}, {"description", "An .mmp file's text."}}},
			{"discard_changes", QJsonObject{{"type", "boolean"}, {"optional", true},
				{"description", "True when the user has agreed to lose the unsaved changes."}}}},
		[&session](const QJsonObject& args) {
			const QString xml = args.contains("xml") ? args.value("xml").toString() : unpacked(args.value("base64").toString());
			if (xml.isEmpty()) { return aideInvalid("Give `base64`, the bytes of a project file, or `xml`."); }
			Song* song = Engine::getSong();
			if (session.mode() == AideSession::Mode::Private && song->isModified() && !args.value("discard_changes").toBool())
			{
				return AideResult::refused("forbidden", "The project has unsaved changes. Ask the user, then save it or pass `discard_changes`.");
			}
			if (!session.loadProjectXml(xml, song->projectFileName())) { return aideInvalid("That is not an LMMS project."); }
			return AideResult(QJsonObject{{"file", song->projectFileName()}});
		});
}

} // namespace lmms
