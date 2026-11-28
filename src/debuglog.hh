// debuglog – the trace of OpusFM in ~/.config/opusfm/debug.log (OPUSFM_DEBUG=0 switches it off).
//
// dbg::start() (once, in main) keeps the log of the previous run as debug.1.log, writes a header (version, built-in
// parts, GTK, kernel, session), and installs a crash handler: on SIGSEGV / SIGABRT / SIGBUS / SIGFPE / SIGILL the
// place in the code (a backtrace) is written before OpusFM dies. A "running" mark tells the next start that the last
// run did not end normally (dbg::previous_crashed(); the report dialog offers to send it). dbg::finish() at a normal
// quit removes the mark. dlog() writes one line with the time of day.
#pragma once

#include <string>

namespace dbg {

void start(const std::string &version, const std::string &parts);
void finish();
bool previous_crashed();
std::string log_path();                // ~/.config/opusfm/debug.log (this run)
std::string previous_log_path();       // ~/.config/opusfm/debug.1.log (the run before)

}  // namespace dbg

void dlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
