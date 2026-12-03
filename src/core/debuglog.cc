#include "debuglog.hh"

#include <gtk/gtk.h>
#include <glib/gstdio.h>

#include <execinfo.h>
#include <sys/utsname.h>
#include <unistd.h>

#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace {

FILE *g_file = nullptr;
bool g_tried = false;
bool g_crashed_before = false;
std::string g_dir, g_mark;

std::string dir() {
    if (g_dir.empty()) {
        gchar *d = g_build_filename(g_get_user_config_dir(), "opusfm", nullptr);
        g_dir = d;
        g_free(d);
    }
    return g_dir;
}

bool enabled() {
    const char *off = g_getenv("OPUSFM_DEBUG");
    return !(off && off[0] == '0');
}

// keep_previous: the log of the last run becomes debug.1.log and a new one starts; otherwise lines are appended (a
// helper run such as --askpass, or a second OpusFM, must not wipe the log of the running one)
void open_log(bool keep_previous) {
    g_tried = true;
    if (!enabled()) return;
    g_mkdir_with_parents(dir().c_str(), 0700);
    std::string cur = dbg::log_path();
    if (keep_previous && g_file_test(cur.c_str(), G_FILE_TEST_EXISTS)) g_rename(cur.c_str(), dbg::previous_log_path().c_str());
    g_file = std::fopen(cur.c_str(), keep_previous ? "w" : "a");
}

// A crash: the place in the code into the log (async-signal-safe calls only), then the default end (core dump …).
void on_crash(int sig) {
    if (g_file) {
        int fd = fileno(g_file);
        const char *name = sig == SIGSEGV ? "SIGSEGV (invalid memory access)" : sig == SIGABRT ? "SIGABRT (aborted)"
                         : sig == SIGBUS ? "SIGBUS" : sig == SIGFPE ? "SIGFPE (arithmetic)" : sig == SIGILL ? "SIGILL" : "signal";
        const char head[] = "\n*** CRASH: ";
        ssize_t r = write(fd, head, sizeof head - 1);
        r = write(fd, name, strlen(name));
        r = write(fd, "\n*** backtrace:\n", 16);
        void *frames[64];
        int n = backtrace(frames, 64);
        backtrace_symbols_fd(frames, n, fd);
        r = write(fd, "*** end\n", 8);
        (void)r;
        fsync(fd);
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

// Is the process of the mark still running (a second OpusFM, not a crash)?
bool opusfm_alive(long pid) {
    if (pid <= 0 || pid == static_cast<long>(getpid())) return false;
    gchar *comm = nullptr;
    gchar *path = g_strdup_printf("/proc/%ld/comm", pid);
    bool alive = g_file_get_contents(path, &comm, nullptr, nullptr) && comm && g_str_has_prefix(comm, "opusfm");
    g_free(comm);
    g_free(path);
    return alive;
}

}  // namespace

namespace dbg {

std::string log_path() { return dir() + "/debug.log"; }
std::string previous_log_path() { return dir() + "/debug.1.log"; }
bool previous_crashed() { return g_crashed_before; }

void start(const std::string &version, const std::string &parts) {
    // the mark of a run: still there (and its process gone) = the last run crashed
    g_mkdir_with_parents(dir().c_str(), 0700);
    g_mark = dir() + "/running";
    gchar *old = nullptr;
    bool other_alive = false;
    if (g_file_get_contents(g_mark.c_str(), &old, nullptr, nullptr)) {
        long pid = old ? std::atol(old) : 0;
        other_alive = opusfm_alive(pid);
        g_crashed_before = !other_alive;
    }
    g_free(old);
    // a second OpusFM keeps the log of the first one (it writes after it, without the old run's log moved away)
    open_log(!other_alive);
    gchar *pid = g_strdup_printf("%ld\n", static_cast<long>(getpid()));
    if (!other_alive) g_file_set_contents(g_mark.c_str(), pid, -1, nullptr);
    g_free(pid);

    if (g_file) {
        struct utsname u {};
        uname(&u);
        GDateTime *now = g_date_time_new_now_local();
        gchar *when = g_date_time_format(now, "%Y-%m-%d %H:%M:%S %z");
        const char *desk = g_getenv("XDG_CURRENT_DESKTOP");
        const char *sess = g_getenv("XDG_SESSION_TYPE");
        std::fprintf(g_file,
                     "=== OpusFM %s started %s\n"
                     "=== parts: %s\n"
                     "=== GTK %u.%u.%u, GLib %u.%u.%u, kernel %s %s, session %s / %s\n"
                     "=== the last run %s\n",
                     version.c_str(), when, parts.empty() ? "-" : parts.c_str(), gtk_get_major_version(),
                     gtk_get_minor_version(), gtk_get_micro_version(), glib_major_version, glib_minor_version,
                     glib_micro_version, u.release, u.machine, sess ? sess : "?", desk ? desk : "?",
                     other_alive ? "is still running (a second OpusFM)" : g_crashed_before ? "did NOT end normally (crash?)"
                                                                         : "ended normally");
        std::fflush(g_file);
        g_free(when);
        g_date_time_unref(now);
    }
    // the crash handler (backtrace() once now: it loads libgcc before a crash would need it)
    void *warm[1];
    backtrace(warm, 1);
    struct sigaction sa {};
    sa.sa_handler = on_crash;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESETHAND;
    for (int s : {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL}) sigaction(s, &sa, nullptr);
}

void finish() {
    dlog("=== quit normally");
    if (!g_mark.empty()) {
        gchar *cur = nullptr;
        if (g_file_get_contents(g_mark.c_str(), &cur, nullptr, nullptr) && cur && std::atol(cur) == static_cast<long>(getpid()))
            g_remove(g_mark.c_str());
        g_free(cur);
    }
}

}  // namespace dbg

void dlog(const char *fmt, ...) {
    if (!g_tried) open_log(false);                 // a run without dbg::start (askpass, magnet …): appends
    if (!g_file) return;
    GDateTime *now = g_date_time_new_now_local();
    std::fprintf(g_file, "%02d:%02d:%02d.%03d ", g_date_time_get_hour(now), g_date_time_get_minute(now),
                 g_date_time_get_second(now), g_date_time_get_microsecond(now) / 1000);
    g_date_time_unref(now);
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(g_file, fmt, ap);
    va_end(ap);
    std::fputc('\n', g_file);
    std::fflush(g_file);
}
