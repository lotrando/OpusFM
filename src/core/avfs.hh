// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// avfs – glue to AVFS (A Virtual File System) to look inside archives.
//
// A GIO/GTK program cannot link libavfs into its main loop, so we use
// the FUSE daemon: `avfsd` mounts a mirror of "/" at ~/.avfs, and
//     /home/me/file.tar.gz   ->   ~/.avfs/home/me/file.tar.gz#/
// shows the archive contents as an ordinary directory. This module maps
// between "real" paths (what the user sees: /home/me/file.tar.gz#/dir) and
// the paths below the mount point (what GIO opens).
#pragma once

#include <string>

namespace avfs {

// Mount point: $OPUSFM_AVFS or ~/.avfs
std::string root();

// Does the file name look like something AVFS can open (tar.gz, zip, ...)?
bool is_archive_name(const std::string &name);

// Is `path` below the AVFS mount point?
bool is_virtual_path(const std::string &path);

// /root/tmp/a.tar.gz#/x  ->  /tmp/a.tar.gz#/x   (paths outside AVFS unchanged)
std::string to_display(const std::string &path);

// /tmp/a.tar.gz#/x  ->  /root/tmp/a.tar.gz#/x   (only if the text contains '#')
std::string from_display(const std::string &text);

// Path of the virtual directory that represents the archive `file_path`.
std::string open_path(const std::string &file_path);

// Parent directory for a path below the mount point. Leaving the root of an
// archive returns the real directory that contains it. `leave_name` receives
// the name of the entry we come from (so the lister can re-select it).
std::string parent_of(const std::string &virtual_path, std::string *leave_name);

// Makes sure avfsd is mounted; starts it if it is installed. On failure
// `error` (optional) says why.
bool ensure_mounted(std::string *error = nullptr);

} // namespace avfs
