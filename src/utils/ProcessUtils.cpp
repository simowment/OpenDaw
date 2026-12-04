#include "ProcessUtils.h"

#include <QCoreApplication>
#include <QFileInfo>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <cerrno>
#  include <csignal>
#endif

namespace OpenDaw {

bool isOtherLiveInstance(qint64 pid)
{
    if (pid <= 0 || pid == QCoreApplication::applicationPid())
        return false;
    const QString ownName = QFileInfo(QCoreApplication::applicationFilePath()).fileName();

#ifdef Q_OS_WIN
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!h)
        return false;
    bool alive = false;
    DWORD code = 0;
    if (GetExitCodeProcess(h, &code) && code == STILL_ACTIVE) {
        wchar_t path[MAX_PATH * 2];
        DWORD len = static_cast<DWORD>(sizeof(path) / sizeof(path[0]));
        // A reused pid belonging to some other program is not a live session.
        if (QueryFullProcessImageNameW(h, 0, path, &len))
            alive = QFileInfo(QString::fromWCharArray(path, static_cast<int>(len))).fileName()
                        .compare(ownName, Qt::CaseInsensitive) == 0;
    }
    CloseHandle(h);
    return alive;
#else
    if (::kill(static_cast<pid_t>(pid), 0) != 0 && errno != EPERM)
        return false;
#  ifdef Q_OS_LINUX
    const QFileInfo exe(QStringLiteral("/proc/%1/exe").arg(pid));
    if (exe.exists())
        return QFileInfo(exe.symLinkTarget()).fileName() == ownName;
#  endif
    return true;
#endif
}

} // namespace OpenDaw
