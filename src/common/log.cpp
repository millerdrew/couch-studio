#include "log.h"
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

Log g_log;

static void stamp(char* out, size_t n, const char* fmt) {
    time_t t = time(nullptr);
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    gmtime_r(&t, &tm);
    strftime(out, n, fmt, &tm);
}

bool Log::open(const char* prefix) {
    static const char* roots[] = {"/data", "/mnt/usb0", "/mnt/usb1"};
    char when[32], buf[256];
    stamp(when, sizeof when, "%Y%m%d-%H%M%S");
    for (const char* r : roots) {
        std::string dir = std::string(r) + "/couch-recorder";
        mkdir(dir.c_str(), 0777);
        dir += "/logs";
        mkdir(dir.c_str(), 0777);
        std::string p = dir + "/" + prefix + "-" + when + ".log";
        fd = ::open(p.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if (fd >= 0) { path = p; base = std::string(r) + "/couch-recorder"; break; }
        snprintf(buf, sizeof buf, "%s: errno %d (%s)  ", r, errno, strerror(errno));
        openErrors += buf;
    }
    return fd >= 0;
}

void Log::line(const char* fmt, ...) {
    char msg[700], when[40], out[800];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> l(m);
    stamp(when, sizeof when, "%Y-%m-%d %H:%M:%S");
    int n = snprintf(out, sizeof out, "[%s UTC] %s\n", when, msg);
    printf("[couch-recorder] %s", out);
    if (fd >= 0) {
        if (write(fd, out, n) != n) recent.push_back("LOG WRITE FAILED errno " + std::to_string(errno));
        fsync(fd);
    }
    recent.push_back(msg);
    while (recent.size() > 12) recent.pop_front();
}
