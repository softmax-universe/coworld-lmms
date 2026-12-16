// The relay of sessions, by itself: where public sessions are listed, and a
// way to one whose owner has no port others can reach. doc/aide-session.md.
//
//   LmmsSessionRelay [PORT [ADDRESS]]
//
// PORT is 7465 unless given, and 0 for any free one; ADDRESS is 127.0.0.1
// unless given, and 0.0.0.0 for every interface. It prints the port it
// listens on as one line of JSON, and runs until it is killed.

#include <QCoreApplication>
#include <cstdio>

#include "AideSessionRelay.h"

int main(int argc, char** argv)
{
	QCoreApplication application(argc, argv);
	lmms::AideSessionRelay relay;
	const quint16 port = argc > 1 ? QByteArray(argv[1]).toUShort() : 7465;
	const QHostAddress address(argc > 2 ? QString::fromLocal8Bit(argv[2]) : QString("127.0.0.1"));
	if (!relay.listen(address, port))
	{
		std::fprintf(stderr, "LmmsSessionRelay could not listen on %s port %d.\n", qPrintable(address.toString()), port);
		return 1;
	}
	std::printf("{\"relay\":{\"port\":%d}}\n", relay.port());
	std::fflush(stdout);
	return application.exec();
}
