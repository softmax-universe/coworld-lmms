/*
 * AideWorkshop.cpp - the cogent changes LMMS itself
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

#include "AideWorkshop.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTimer>
#include <memory>

#include "AideChatView.h"
#include "AideSurface.h"
#include "ConfigManager.h"
#include "Engine.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "Song.h"

namespace lmms
{

namespace
{

// The most of a file, a patch or a tool's output that is sent to the cogent in one answer.
constexpr qsizetype MostText = 600 * 1024;
constexpr qsizetype MostOutput = 8000;
// A build of all of LMMS, and its tests on a busy machine, end well inside these.
constexpr int BuildMs = 45 * 60 * 1000;
constexpr int TestMs = 15 * 60 * 1000;
constexpr int GitMs = 60 * 1000;
// How many changes that were not taken the sensor still tells of.
constexpr int FailuresKept = 3;

// What a tool that ran to its end said, and whether it ended with 0.
struct Outcome
{
	bool ok = false;
	QString output;
};

// The part of a build's or a test's output that says what went wrong: from the first failure on.
QString whatFailed(const QString& output)
{
	static const QStringList marks{"FAILED:", "FAIL!", "error:", "fatal:"};
	qsizetype from = -1;
	for (const QString& mark : marks)
	{
		const qsizetype at = output.indexOf(mark);
		if (at >= 0 && (from < 0 || at < from)) { from = at; }
	}
	if (from < 0) { return output.right(MostOutput); }
	// From the start of that line.
	from = output.lastIndexOf('\n', from) + 1;
	return output.mid(from, MostOutput);
}

class Workshop : public QObject
{
public:
	Workshop(AideSurface& surface, AideWorkshopSetup setup) :
		QObject(&surface),
		m_surface(surface),
		m_setup(std::move(setup))
	{
		look();
		m_running = m_built;
	}

	// The state of the workshop, as the sensor pushes it.
	QJsonObject reading() const
	{
		QJsonObject reading{{"repository", m_repository}, {"branch", m_branch}, {"published", m_published},
			{"running", m_running}, {"built", m_built}, {"restart_waits", m_built != m_running}};
		QJsonArray changes;
		// Commits here are one after another: this copy runs those up to the one it was started on.
		bool run = m_running != m_published;
		for (const auto& [commit, summary] : m_changes)
		{
			changes.append(QJsonObject{{"commit", commit}, {"summary", summary}, {"running", run}});
			if (commit == m_running) { run = false; }
		}
		reading.insert("changes", changes);
		if (m_job) { reading.insert("job", QJsonObject{{"change", m_job->number}, {"summary", m_job->summary}, {"step", m_job->step}}); }
		reading.insert("failed", m_failed);
		return reading;
	}

	// One file of the source, the names in one folder of it, the patch that is not in the repository, or the state.
	AideResult read(const QJsonObject& args) const
	{
		if (args.value("unpublished").toBool())
		{
			const Outcome patch = git({"diff", "--binary", m_published, "HEAD"});
			if (!patch.ok) { return aideFailed(patch.output.left(MostOutput)); }
			if (patch.output.size() > MostText) { return tooLarge("The patch", patch.output.size()); }
			return AideResult(QJsonObject{{"from", m_published}, {"to", m_built}, {"patch", patch.output}});
		}
		if (!args.contains("path")) { return AideResult(reading()); }

		const QString root = QDir(m_setup.source).canonicalPath();
		const QString asked = args.value("path").toString();
		const QString path = QFileInfo(QDir(root).filePath(asked)).canonicalFilePath();
		if (path.isEmpty()) { return AideResult::refused("not_found", QString("The source has no `%1`.").arg(asked)); }
		if (path != root && !path.startsWith(root + '/')) { return aideInvalid("`path` is a path inside the source."); }
		const QString inRoot = QDir(root).relativeFilePath(path);
		if (QFileInfo(path).isDir())
		{
			QJsonArray entries;
			const auto found = QDir(path).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden, QDir::Name);
			for (const QFileInfo& entry : found)
			{
				if (entry.fileName() != ".git") { entries.append(entry.fileName() + (entry.isDir() ? "/" : "")); }
			}
			return AideResult(QJsonObject{{"path", inRoot}, {"entries", entries}});
		}
		QFile file(path);
		if (!file.open(QIODevice::ReadOnly)) { return aideFailed(QString("`%1` cannot be read.").arg(asked)); }
		if (file.size() > MostText) { return tooLarge(QString("`%1`").arg(asked), file.size()); }
		const QByteArray bytes = file.readAll();
		if (bytes.contains('\0')) { return aideInvalid(QString("`%1` is not text.").arg(asked)); }
		return AideResult(QJsonObject{{"path", inRoot}, {"text", QString::fromUtf8(bytes)}});
	}

	AideResult change(const QJsonObject& args)
	{
		QString patch = args.value("patch").toString();
		const QString summary = args.value("summary").toString().simplified();
		if (patch.trimmed().isEmpty()) { return aideInvalid("`patch` is a unified diff, as `git diff` writes it."); }
		if (summary.isEmpty() || summary.size() > 200) { return aideInvalid("`summary` is one line of at most 200 characters."); }
		if (m_job) { return busy(); }
		// A file that was only touched is not a changed one.
		git({"update-index", "-q", "--refresh"});
		// What is committed is this change and nothing the user had ready for a commit of their own.
		if (!git({"diff", "--cached", "--quiet"}).ok)
		{
			return aideFailed("The user's checkout has changes staged for a commit of their own. Nothing is changed until they are committed or unstaged.");
		}
		if (!patch.endsWith('\n')) { patch.append('\n'); }
		auto file = std::make_unique<QTemporaryFile>(QDir::tempPath() + "/lmms-change-XXXXXX.patch");
		if (!file->open() || file->write(patch.toUtf8()) < 0) { return aideFailed("The patch could not be written to disk."); }
		file->close();

		m_job = Job{++m_changesAsked, summary, "applying", std::move(file)};
		told();
		// The line counts in a hunk's header are taken from the hunk itself: a patch written by hand often has them wrong.
		run({m_setup.git, "apply", "--index", "--recount", "--whitespace=nowarn", m_job->patch->fileName()}, GitMs, [this](const Outcome& applied) {
			if (!applied.ok) { return failed("apply", applied.output, false); }
			build();
		});
		return AideResult(QJsonObject{{"change", m_job->number}, {"step", m_job->step}});
	}

	AideResult restart(const QJsonObject&)
	{
		if (m_job) { return busy(); }
		if (m_built == m_running) { return aideInvalid("Nothing is built that this copy of LMMS does not already run."); }
		// After the answer has gone out: this copy ends there.
		QTimer::singleShot(500, this, [this] { m_setup.restart(); });
		return AideResult(QJsonObject{{"restarting", true}, {"from", m_running}, {"to", m_built}});
	}

private:
	struct Job
	{
		int number = 0;
		QString summary;
		QString step;
		std::unique_ptr<QTemporaryFile> patch;
	};

	static AideResult tooLarge(const QString& what, qint64 size)
	{
		return AideResult::refused("too_large", QString("%1 is %2 bytes, and one pull returns at most %3.").arg(what).arg(size).arg(MostText));
	}

	AideResult busy() const
	{
		return AideResult::refused("busy", QString("Change %1 is at `%2`. The `workshop` sensor says when it is over.")
			.arg(m_job->number).arg(m_job->step), {{"retry_after_ms", 15000}});
	}

	void told() { m_surface.aide()->sensorChanged("workshop"); }

	void step(const QString& name)
	{
		m_job->step = name;
		told();
	}

	void build()
	{
		step("building");
		run(m_setup.build, BuildMs, [this](const Outcome& built) {
			if (!built.ok) { return failed("build", built.output, true); }
			test();
		});
	}

	// The tests run side by side. The change is taken when all have passed.
	void test()
	{
		if (m_setup.tests.isEmpty()) { return commit(); }
		step("testing");
		const auto left = std::make_shared<int>(m_setup.tests.size());
		const auto wrong = std::make_shared<QString>();
		for (const QStringList& test : m_setup.tests)
		{
			run(test, TestMs, [this, left, wrong, test](const Outcome& tested) {
				if (!tested.ok) { wrong->append(QString("%1:\n%2\n").arg(QFileInfo(test.first()).fileName(), whatFailed(tested.output))); }
				if (--*left > 0) { return; }
				if (!wrong->isEmpty()) { return failed("test", *wrong, true); }
				commit();
			});
		}
	}

	// On a branch of the cogent's own: the branch the user was on is left where it was.
	void commit()
	{
		step("committing");
		const auto made = [this](const Outcome& committed) {
			if (!committed.ok) { return failed("commit", committed.output, true); }
			over();
		};
		const QStringList commit{m_setup.git, "commit", "--no-verify", "-m", m_job->summary,
			"-m", "Written by the user's cogent. LMMS applied it, built it and ran its tests."};
		if (m_branch.startsWith("cogent/")) { return run(commit, GitMs, made); }
		const QString branch = "cogent/" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss");
		run({m_setup.git, "switch", "-c", branch}, GitMs, [this, commit, made](const Outcome& switched) {
			if (!switched.ok) { return failed("commit", switched.output, true); }
			run(commit, GitMs, made);
		});
	}

	// The change is not taken: the source is put back as it was, and with it what is built.
	void failed(const QString& at, const QString& output, bool applied)
	{
		m_failed.append(QJsonObject{{"change", m_job->number}, {"summary", m_job->summary}, {"at", at},
			{"output", at == "apply" ? output.left(MostOutput) : whatFailed(output)}});
		while (m_failed.size() > FailuresKept) { m_failed.removeFirst(); }
		if (!applied) { return over(); }
		step("restoring");
		run({m_setup.git, "apply", "--index", "-R", "--recount", "--whitespace=nowarn", m_job->patch->fileName()}, GitMs, [this](const Outcome& reverted) {
			if (!reverted.ok) { qWarning("The workshop could not take a change out again: %s", qPrintable(reverted.output)); }
			run(m_setup.build, BuildMs, [this](const Outcome&) { over(); });
		});
	}

	void over()
	{
		m_job.reset();
		look();
		told();
	}

	// Reads from git what the source is: where it came from, and what was committed here since.
	void look()
	{
		m_repository = git({"remote", "get-url", "origin"}).output.trimmed();
		m_branch = git({"branch", "--show-current"}).output.trimmed();
		m_built = git({"rev-parse", "HEAD"}).output.trimmed();
		// The newest commit the repository has is under the ones only this checkout has.
		const int unpublished = git({"rev-list", "--count", "HEAD", "--not", "--remotes"}).output.trimmed().toInt();
		const Outcome published = git({"rev-parse", QString("HEAD~%1").arg(unpublished)});
		m_published = published.ok ? published.output.trimmed() : m_built;
		m_changes.clear();
		const QString log = git({"log", "--reverse", "--format=%H%x1f%s", m_published + "..HEAD"}).output;
		for (const QString& line : log.split('\n', Qt::SkipEmptyParts))
		{
			m_changes.append({line.section(QChar(0x1f), 0, 0), line.section(QChar(0x1f), 1)});
		}
	}

	// A question to git, answered at once.
	Outcome git(const QStringList& args) const
	{
		QProcess process;
		process.setWorkingDirectory(m_setup.source);
		process.setProcessChannelMode(QProcess::MergedChannels);
		process.start(m_setup.git, args);
		if (!process.waitForFinished(GitMs)) { return {false, process.errorString()}; }
		return {process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0, QString::fromUtf8(process.readAll())};
	}

	// Runs a program in the source while LMMS goes on, and says how it ended.
	void run(const QStringList& command, int withinMs, std::function<void(const Outcome&)> then)
	{
		auto* process = new QProcess(this);
		process->setWorkingDirectory(m_setup.source);
		process->setProcessChannelMode(QProcess::MergedChannels);
		process->setStandardInputFile(QProcess::nullDevice());
		// What a restart told this copy is not for the programs it starts.
		QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
		environment.remove(AideResumeVariable);
		process->setProcessEnvironment(environment);
		const auto ended = std::make_shared<bool>(false);
		const auto end = [process, ended, then = std::move(then)](bool ok, const QString& more) {
			if (*ended) { return; }
			*ended = true;
			const QString output = QString::fromUtf8(process->readAll()) + more;
			process->deleteLater();
			then({ok, output});
		};
		connect(process, &QProcess::finished, this, [end](int code, QProcess::ExitStatus status) {
			end(status == QProcess::NormalExit && code == 0, {});
		});
		connect(process, &QProcess::errorOccurred, this, [end, command](QProcess::ProcessError error) {
			if (error == QProcess::FailedToStart) { end(false, QString("`%1` could not be started.").arg(command.first())); }
		});
		QTimer::singleShot(withinMs, process, [process, end, withinMs] {
			process->kill();
			end(false, QString("\nStopped after %1 minutes.").arg(withinMs / 60000));
		});
		process->start(command.first(), command.mid(1));
	}

	AideSurface& m_surface;
	const AideWorkshopSetup m_setup;
	QString m_repository;
	QString m_branch;
	QString m_published;
	QString m_built;
	// The commit this copy of LMMS was started on.
	QString m_running;
	QList<std::pair<QString, QString>> m_changes;
	std::optional<Job> m_job;
	int m_changesAsked = 0;
	QJsonArray m_failed;
};

// The chat window, where LMMS has its window and a link to the cogent.
QWidget* chatWindow()
{
	return gui::getGUI() ? gui::getGUI()->getAideChatView() : nullptr;
}

// Leaves this copy of LMMS for the one that is built, with the project as it is.
void restartLmms()
{
	const QString note = aideSaveForRestart(ConfigManager::inst()->workingDir());
	if (note.isEmpty())
	{
		qWarning("The project could not be saved for a restart, so LMMS goes on as it is.");
		return;
	}
	QProcess next;
	next.setProgram(QCoreApplication::applicationFilePath());
	// As this copy was started: with its configuration, and the project it was given, which the note comes before.
	next.setArguments(QCoreApplication::arguments().mid(1));
	QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
	environment.insert(AideResumeVariable, note);
	next.setProcessEnvironment(environment);
	if (!next.startDetached())
	{
		qWarning("The new copy of LMMS could not be started, so this one goes on.");
		return;
	}
	// The project is in the note's hands: nothing is left to recover, and nothing to ask the user about.
	QFile::remove(ConfigManager::inst()->recoveryFile());
	QCoreApplication::exit(0);
}

} // namespace

std::optional<AideWorkshopSetup> aideWorkshopOfThisBuild()
{
#if defined(LMMS_AIDE_SOURCE_DIR) && defined(LMMS_AIDE_BUILD_DIR) && defined(LMMS_AIDE_CMAKE) && defined(LMMS_AIDE_GIT)
	if (qEnvironmentVariable("LMMS_AIDE_WORKSHOP") == "0") { return {}; }
	const QString source = LMMS_AIDE_SOURCE_DIR;
	const QString built = LMMS_AIDE_BUILD_DIR;
	// A copy that was installed or moved is not the one a build here would replace.
	if (QDir(QCoreApplication::applicationDirPath()).canonicalPath() != QDir(built).canonicalPath()) { return {}; }
	if (!QFileInfo::exists(source + "/.git") || !QFileInfo::exists(LMMS_AIDE_GIT) || !QFileInfo::exists(LMMS_AIDE_CMAKE)) { return {}; }
	AideWorkshopSetup setup;
	setup.source = source;
	setup.git = LMMS_AIDE_GIT;
	setup.build = {LMMS_AIDE_CMAKE, "--build", built};
	for (const char* test : {"AideSurfaceTest", "AideViewTest", "AideWorkshopTest"}) { setup.tests.append({built + "/tests/" + test}); }
	setup.restart = restartLmms;
	return setup;
#else
	return {};
#endif
}

void registerAideWorkshop(AideSurface& surface, const AideWorkshopSetup& setup)
{
	auto* workshop = new Workshop(surface, setup);
	surface.addSensor("workshop",
		"LMMS's own source, and what has been changed in it. This copy of LMMS was built on the user's machine from a "
		"checkout of `repository`. `published` is the newest commit of that checkout which the repository has, and "
		"`changes` are the commits made here since, the oldest first: `running` says whether this copy runs one yet. "
		"`built` is the commit that is built now, and `restart_waits` whether it differs from the one this copy runs. "
		"`job` is the change being worked on, with its `step`. `failed` are the last changes that were not taken, each "
		"with the step it failed `at` (`apply`, `build`, `test` or `commit`) and that step's `output`. "
		"Pulled with `{\"path\": PATH}` it is one file of the source as it is here, or the names in one folder (`\"\"` "
		"is the root). Pulled with `{\"unpublished\": true}` it is the patch from `published` to `built`. "
		"doc/aide.md says how the parts of LMMS that are for you fit together.",
		AideSubscribe::state(1000, [workshop] { return QJsonValue(workshop->reading()); }),
		{{"path", QJsonObject{{"type", "string"}, {"optional", true}}}, {"unpublished", QJsonObject{{"type", "boolean"}, {"optional", true}}}},
		[workshop](const QJsonObject& args, AideReply reply) { reply(workshop->read(args)); });
	surface.addActuator("change_app",
		"Changes LMMS itself. `patch` is a unified diff of the source as it is here, as `git diff` writes it, with paths "
		"from the root of the repository. `summary` is one line that says what the change is for: it is the commit's "
		"subject, and the user's changelog. This answers at once. LMMS then applies the patch, builds, and runs its "
		"tests, which takes from one to several minutes, and the `workshop` sensor says how each step went. A patch "
		"that does not apply, build or pass is taken out again whole. One that passes is committed on a `cogent/` "
		"branch of the user's checkout, and waits there: this copy of LMMS runs on as it was until it is restarted, so "
		"several changes can be built before one restart. One change is worked on at a time.",
		{{"patch", QJsonObject{{"type", "string"}}}, {"summary", QJsonObject{{"type", "string"}, {"maxLength", 200}}}},
		[workshop](const QJsonObject& args) { return workshop->change(args); });
	surface.addActuator("restart_app",
		"Restarts LMMS as `change_app` has built it. LMMS's window closes in front of the user and is back some seconds "
		"later with the same project, saved or not. Playback stops, the undo history is lost, and every `id` is new. "
		"LMMS then connects again and sends its registration again, with whatever the changes added to it. Refused "
		"when nothing is built that this copy does not already run. The user gets the same by quitting LMMS and "
		"starting it again.",
		{}, [workshop](const QJsonObject& args) { return workshop->restart(args); });
}

QString aideSaveForRestart(const QString& folder)
{
	Song* song = Engine::getSong();
	// The chat is where the user reads that LMMS was restarted: it comes back open if it was.
	const QWidget* chat = chatWindow();
	QJsonObject note{{"file", song->projectFileName()}, {"chat", chat && chat->isVisible()}};
	// A project that is on disk as it is here needs no copy.
	if (song->isModified() || song->projectFileName().isEmpty())
	{
		const QString project = QDir(folder).filePath("restart.mmp");
		if (!song->saveProjectFile(project)) { return {}; }
		note.insert("project", project);
	}
	const QString path = QDir(folder).filePath("restart.json");
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly) || file.write(QJsonDocument(note).toJson()) < 0) { return {}; }
	return path;
}

bool aideResumeAfterRestart(const QString& path)
{
	QFile file(path);
	if (path.isEmpty() || !file.open(QIODevice::ReadOnly)) { return false; }
	const QJsonObject note = QJsonDocument::fromJson(file.readAll()).object();
	file.remove();
	const QString name = note.value("file").toString();
	const QString project = note.value("project").toString();
	Song* song = Engine::getSong();
	if (!project.isEmpty())
	{
		song->loadUnsavedProject(project, name);
		QFile::remove(project);
	}
	else if (!name.isEmpty()) { song->loadProject(name); }
	else { song->createNewProject(); }
	if (note.value("chat").toBool() && chatWindow() && !chatWindow()->isVisible()) { gui::getGUI()->mainWindow()->toggleCogentWin(); }
	return true;
}

} // namespace lmms
