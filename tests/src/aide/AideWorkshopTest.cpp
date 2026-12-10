/*
 * AideWorkshopTest.cpp - the cogent changes the program's own source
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

#include <QtTest>

#include "AideSurface.h"
#include "AideTestCogent.h"
#include "AideWorkshop.h"

using namespace lmms;

// The workshop, at work on a small checkout of this test's own: a file, a
// script that stands for the build and one that stands for the tests. The
// cogent in this test sends changes as a cogent does and sees what one sees.
// LMMS's own source, its build and a restart of LMMS are not touched here.
class AideWorkshopTest : public QObject
{
	Q_OBJECT
private:
	QTemporaryDir m_folder;
	QString m_source;
	QString m_git;
	AideTestCogent* m_cogent = nullptr;
	AideSurface* m_surface = nullptr;
	int m_restarts = 0;

	QString git(const QStringList& args, const QString& in = {})
	{
		QProcess process;
		process.setWorkingDirectory(in.isEmpty() ? m_source : in);
		process.setProcessChannelMode(QProcess::MergedChannels);
		process.start(m_git, args);
		process.waitForFinished();
		if (process.exitCode() != 0) { qWarning() << args << process.readAll(); }
		return QString::fromUtf8(process.readAll()).trimmed();
	}

	void write(const QString& name, const QString& text)
	{
		QFile file(m_source + "/" + name);
		QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
		file.write(text.toUtf8());
	}

	QString text(const QString& name)
	{
		QFile file(m_source + "/" + name);
		return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
	}

	// The patch that makes app.txt read `text`, with the source left as it is.
	QString patchTo(const QString& text)
	{
		const QString before = this->text("app.txt");
		write("app.txt", text);
		const QString patch = git({"diff"}) + "\n";
		write("app.txt", before);
		return patch;
	}

	QJsonObject reading() { return m_cogent->pull("workshop").value("result").toObject().value("value").toObject(); }

	// Sends a change and waits until the workshop is done with it.
	QJsonObject changed(const QString& patch, const QString& summary)
	{
		const QJsonObject answer = m_cogent->act("change_app", {{"patch", patch}, {"summary", summary}});
		if (!answer.contains("result")) { return answer; }
		QTest::qWaitFor([this] { return !reading().contains("job"); }, 30000);
		return answer.value("result").toObject().value("result").toObject();
	}

private slots:
	void initTestCase()
	{
		m_git = QStandardPaths::findExecutable("git");
		if (m_git.isEmpty()) { QSKIP("This test needs git."); }
		QVERIFY(m_folder.isValid());
		m_source = m_folder.filePath("source");
		const QString origin = m_folder.filePath("origin.git");
		git({"init", "--quiet", "--bare", origin}, m_folder.path());
		git({"init", "--quiet", "-b", "main", m_source}, m_folder.path());
		git({"config", "user.name", "A user"});
		git({"config", "user.email", "user@example.com"});
		git({"config", "commit.gpgsign", "false"});
		write("app.txt", "one\ntwo\nthree\n");
		// The build takes a moment, and refuses a word; the tests refuse another.
		write("build.sh", "sleep 0.4\nif grep -q broken app.txt; then echo 'app.txt:2: error: broken is not a number'; exit 1; fi\n");
		write("test.sh", "if grep -q eleven app.txt; then echo 'FAIL!  : eleven is too many'; exit 1; fi\n");
		git({"add", "."});
		git({"commit", "--quiet", "-m", "The app"});
		git({"remote", "add", "origin", origin});
		git({"push", "--quiet", "origin", "main"});

		m_cogent = new AideTestCogent;
		m_surface = new AideSurface(this);
		AideWorkshopSetup setup;
		setup.source = m_source;
		setup.git = m_git;
		setup.build = {"/bin/sh", "build.sh"};
		setup.tests = {{"/bin/sh", "test.sh"}, {"/bin/sh", "-c", "true"}};
		setup.restart = [this] { ++m_restarts; };
		registerAideWorkshop(*m_surface, setup);
		m_surface->start();
		QVERIFY(m_cogent->greeted());
	}

	void cleanupTestCase()
	{
		delete m_surface;
		delete m_cogent;
	}

	void theSourceIsToldAsItIs()
	{
		QVERIFY(m_cogent->registered("sensors").contains("workshop"));
		QVERIFY(m_cogent->registered("actuators").contains("change_app"));
		QVERIFY(m_cogent->registered("actuators").contains("restart_app"));

		const QString head = git({"rev-parse", "HEAD"});
		const QJsonObject workshop = reading();
		QCOMPARE(workshop.value("repository").toString(), m_folder.filePath("origin.git"));
		QCOMPARE(workshop.value("branch").toString(), QString("main"));
		QCOMPARE(workshop.value("published").toString(), head);
		QCOMPARE(workshop.value("running").toString(), head);
		QCOMPARE(workshop.value("built").toString(), head);
		QCOMPARE(workshop.value("restart_waits").toBool(), false);
		QVERIFY(workshop.value("changes").toArray().isEmpty());
		QVERIFY(!workshop.contains("job"));

		// A file, a folder, and nothing outside the source.
		const QJsonObject file = m_cogent->pull("workshop", {{"path", "app.txt"}}).value("result").toObject().value("value").toObject();
		QCOMPARE(file.value("text").toString(), QString("one\ntwo\nthree\n"));
		const QJsonObject root = m_cogent->pull("workshop", {{"path", ""}}).value("result").toObject().value("value").toObject();
		QCOMPARE(root.value("entries").toArray(), (QJsonArray{"app.txt", "build.sh", "test.sh"}));
		QCOMPARE(AideTestCogent::kindOf(m_cogent->pull("workshop", {{"path", "nothing.txt"}})), QString("not_found"));
		QCOMPARE(AideTestCogent::kindOf(m_cogent->pull("workshop", {{"path", "../origin.git/HEAD"}})), QString("invalid"));
		QCOMPARE(AideTestCogent::kindOf(m_cogent->pull("workshop", {{"path", "/bin/sh"}})), QString("invalid"));

		// Nothing is built yet that this copy does not run.
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("restart_app", {})), QString("invalid"));
		QCOMPARE(m_restarts, 0);
	}

	void aChangeThatPassesIsCommittedAndWaits()
	{
		const QString before = git({"rev-parse", "HEAD"});
		QVERIFY(m_cogent->subscribe("workshop").contains("result"));
		const QJsonObject asked = changed(patchTo("one\n2\nthree\n"), "Write two as a figure");
		QCOMPARE(asked.value("change").toInt(), 1);
		QCOMPARE(asked.value("step").toString(), QString("applying"));

		const QJsonObject workshop = reading();
		QCOMPARE(text("app.txt"), QString("one\n2\nthree\n"));
		QVERIFY(git({"status", "--porcelain"}).isEmpty());
		// On a branch of the cogent's own, with the user's branch where it was.
		QVERIFY2(workshop.value("branch").toString().startsWith("cogent/"), qPrintable(workshop.value("branch").toString()));
		QCOMPARE(git({"rev-parse", "main"}), before);
		QCOMPARE(git({"log", "-1", "--format=%s"}), QString("Write two as a figure"));
		QCOMPARE(workshop.value("published").toString(), before);
		QCOMPARE(workshop.value("running").toString(), before);
		QCOMPARE(workshop.value("built").toString(), git({"rev-parse", "HEAD"}));
		QCOMPARE(workshop.value("restart_waits").toBool(), true);
		const QJsonArray changes = workshop.value("changes").toArray();
		QCOMPARE(changes.size(), 1);
		QCOMPARE(changes.first().toObject().value("summary").toString(), QString("Write two as a figure"));
		QCOMPARE(changes.first().toObject().value("running").toBool(), false);
		QVERIFY(workshop.value("failed").toArray().isEmpty());
		// The cogent that subscribed is told how it ended.
		QVERIFY(QTest::qWaitFor([this] { return m_cogent->newest("workshop").value("restart_waits").toBool(); }, 5000));

		const QJsonObject unpublished = m_cogent->pull("workshop", {{"unpublished", true}}).value("result").toObject().value("value").toObject();
		QVERIFY(unpublished.value("patch").toString().contains("+2\n"));
		QCOMPARE(unpublished.value("from").toString(), before);

		// A second one adds to the first, and both wait for one restart.
		changed(patchTo("one\n2\n3\n"), "Write three as a figure");
		QCOMPARE(reading().value("changes").toArray().size(), 2);
		QCOMPARE(git({"rev-list", "--count", "main..HEAD"}), QString("2"));
	}

	void aChangeThatFailsIsTakenOutWhole()
	{
		const QString before = git({"rev-parse", "HEAD"});
		const QString was = text("app.txt");

		// It does not build.
		changed(patchTo("one\nbroken\n3\n"), "Break it");
		QJsonArray failed = reading().value("failed").toArray();
		QCOMPARE(failed.size(), 1);
		QCOMPARE(failed.last().toObject().value("at").toString(), QString("build"));
		QCOMPARE(failed.last().toObject().value("summary").toString(), QString("Break it"));
		QVERIFY2(failed.last().toObject().value("output").toString().startsWith("app.txt:2: error: broken is not a number"),
			qPrintable(failed.last().toObject().value("output").toString()));
		QCOMPARE(text("app.txt"), was);
		QVERIFY(git({"status", "--porcelain"}).isEmpty());
		QCOMPARE(git({"rev-parse", "HEAD"}), before);

		// It builds, and a test fails.
		changed(patchTo("one\n2\n3\neleven\n"), "Add eleven");
		failed = reading().value("failed").toArray();
		QCOMPARE(failed.last().toObject().value("at").toString(), QString("test"));
		QVERIFY(failed.last().toObject().value("output").toString().contains("FAIL!  : eleven is too many"));
		QCOMPARE(text("app.txt"), was);
		QCOMPARE(git({"rev-parse", "HEAD"}), before);

		// It is not a patch of this source.
		changed("--- a/app.txt\n+++ b/app.txt\n@@ -1,3 +1,3 @@\n uno\n-dos\n+2\n tres\n", "Change another app");
		failed = reading().value("failed").toArray();
		QCOMPARE(failed.last().toObject().value("at").toString(), QString("apply"));
		QVERIFY(!failed.last().toObject().value("output").toString().isEmpty());
		QVERIFY(git({"status", "--porcelain"}).isEmpty());
		QCOMPARE(reading().value("changes").toArray().size(), 2);

		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("change_app", {{"patch", ""}, {"summary", "Nothing"}})), QString("invalid"));
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("change_app", {{"patch", patchTo("1\n2\n3\n")}})), QString("invalid"));
	}

	void aPatchWrittenByHandIsTaken()
	{
		// The counts in the hunk's header are wrong, as they often are in a patch that no tool wrote.
		changed("--- a/app.txt\n+++ b/app.txt\n@@ -1,7 +1,9 @@\n-one\n+1\n 2\n 3\n", "Write one as a figure");
		QCOMPARE(text("app.txt"), QString("1\n2\n3\n"));
		QCOMPARE(reading().value("changes").toArray().size(), 3);
	}

	void oneChangeIsWorkedOnAtATime()
	{
		const QJsonObject first = m_cogent->act("change_app", {{"patch", patchTo("1\n2\n3\n4\n")}, {"summary", "Add four"}});
		QVERIFY(first.contains("result"));
		const QJsonObject second = m_cogent->act("change_app", {{"patch", patchTo("1\n2\n3\n5\n")}, {"summary", "Add five"}});
		QCOMPARE(AideTestCogent::kindOf(second), QString("busy"));
		// And LMMS is not restarted under a build.
		QCOMPARE(AideTestCogent::kindOf(m_cogent->act("restart_app", {})), QString("busy"));
		QVERIFY(QTest::qWaitFor([this] { return !reading().contains("job"); }, 30000));
		QCOMPARE(text("app.txt"), QString("1\n2\n3\n4\n"));
	}

	void whatTheUserStagedIsNotCommitted()
	{
		write("build.sh", text("build.sh") + "# the user's own\n");
		git({"add", "build.sh"});
		const QJsonObject answer = m_cogent->act("change_app", {{"patch", patchTo("1\n2\n3\n4\n5\n")}, {"summary", "Add five"}});
		QCOMPARE(AideTestCogent::kindOf(answer), QString("failed"));
		QVERIFY(!reading().contains("job"));
		git({"reset", "--quiet", "--hard"});
	}

	void aRestartLeavesForWhatIsBuilt()
	{
		const QJsonObject answer = m_cogent->act("restart_app", {});
		const QJsonObject said = answer.value("result").toObject().value("result").toObject();
		QCOMPARE(said.value("restarting").toBool(), true);
		QCOMPARE(said.value("to").toString(), git({"rev-parse", "HEAD"}));
		// After the answer.
		QCOMPARE(m_restarts, 0);
		QVERIFY(QTest::qWaitFor([this] { return m_restarts == 1; }, 3000));
	}
};

QTEST_GUILESS_MAIN(AideWorkshopTest)
#include "AideWorkshopTest.moc"
