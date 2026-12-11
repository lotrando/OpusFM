// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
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

// The watchdog: a thread of its own checks that the window answers. Silent for 10 s (the main thread hangs, e.g. on
// a disk or a server that does not answer in the kernel), it writes into the log what every thread waits on and
// which disks and network folders are open, straight onto the disk (it outlives a hard restart; the next start
// offers the report). heartbeat() comes from the main loop every second, with what the window shows.
void start_watchdog();
void heartbeat(const std::string &context);

}  // namespace dbg

void dlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
