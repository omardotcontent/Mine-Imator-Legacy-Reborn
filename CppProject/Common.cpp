#include "Common.hpp"
#include <QMutex>
#include <QMutexLocker>
#if !OS_WINDOWS
#include <execinfo.h>
#include <cstdlib>
#endif

namespace CppProject
{
	void Printer::Line(QString text)
	{
		static QMutex logMutex;
		QMutexLocker lock(&logMutex);
	#if OS_WINDOWS
	#if RELEASE_MODE
		QString logFile = QCoreApplication::applicationDirPath() + "/Data/log.txt";
	#else
		QString logFile = QDir::currentPath() + "/log.txt";
	#endif
	#else
		QString logFile = QDir::homePath() + "/" APP_STORAGE_NAME "/log.txt";
	#endif
		QFile file(logFile);
		AddPerms(file);
		if (!file.open(QFile::Append))
			return;

		int ind = indent;
		while (ind--)
			text.insert(0, "   ");

		static QLocale localFormat;
		text.insert(0, QDateTime::currentDateTime().toString(localFormat.timeFormat(QLocale::LongFormat)) + " ");

		QTextStream stream(&file);
		stream << text << "\n";

	#if DEBUG_MODE
		std::cout << text.toStdString() << std::endl;
	#endif
	}

	void Printer::Warning(QString text)
	{
		Printer::Line("[WARNING] " + text);
	}

	void Printer::Fatal(QString text)
	{
		Printer::Line("[FATAL ERROR] " + text);
	#if !OS_WINDOWS
		void* frames[24];
		int frameCount = backtrace(frames, 24);
		if (char** symbols = backtrace_symbols(frames, frameCount))
		{
			for (int i = 0; i < frameCount; i++)
				Printer::Line(QString("   #%1 %2").arg(i).arg(symbols[i]));
			std::free(symbols);
		}
	#endif
		throw text;
	}

	RealType Random::Get(RealType max)
	{
		ThreadData& data = threadData[omp_get_thread_num()];
		return data.dist(data.gen) * max;
	}

	void Random::Set(IntType seed)
	{
		ThreadData& data = threadData[omp_get_thread_num()];
		data.seed = seed;
		data.gen = std::mt19937(data.seed);
	}

	uint16_t Random::GetSeed()
	{
		ThreadData& data = threadData[omp_get_thread_num()];
		return data.seed;
	}
}
