#include "instance.h"
#include "project.h"

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

// The lock is flock() on a file in the project folder. The system drops it when the program ends, however it ends
// (also a crash or kill -9), so a leftover lock file never blocks the next start.
static int g_lock_fd = -1;                      // kept open for the whole run

bool instance_acquire() {
    const fs::path dir = project_dir();
    const std::string lock = (dir / ".lock").string();
    g_lock_fd = ::open(lock.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (g_lock_fd < 0) return true;             // can't make the file (read-only home?): don't block the program over it
    if (::flock(g_lock_fd, LOCK_EX | LOCK_NB) == 0) {
        std::error_code ec;
        fs::remove(dir / ".raise", ec);         // a request left over from a copy that has since ended is not for us
        return true;
    }
    ::close(g_lock_fd);
    g_lock_fd = -1;
    const std::string raise = (dir / ".raise").string();      // "please come to the front": the other copy looks for this file
    const int fd = ::open(raise.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
    if (fd >= 0) ::close(fd);
    return false;
}

bool instance_raise_requested() {
    static const fs::path raise_file = project_dir() / ".raise";
    std::error_code ec;
    return fs::remove(raise_file, ec);                        // true only if the file was there
}
