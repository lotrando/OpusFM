// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// connections – saved servers (SFTP, FTP, SMB, WebDAV): name, protocol, host, port, user, start folder.
// Stored in ~/.config/opusfm/connections.conf. Passwords only in the system keyring (libsecret, optional), never in the file.
#pragma once

#include <gtk/gtk.h>

#include <functional>
#include <string>
#include <vector>

namespace connections {

// Window with the list of servers. `connect` gets the finished address (e.g. sftp://user@host:2222/dir).
void open(GtkWindow *parent, std::function<void(const std::string &url, const std::string &password)> connect);

// The name of the saved server for a connected address (scheme "sftp"/"ftp"/…, host, port 0 = any, user "" = any);
// "" when no saved server matches.
std::string saved_name(const std::string &scheme, const std::string &host, int port, const std::string &user);

// SMB mounted by the kernel (CIFS, see the Connections window): is this mount point one, and unmount it
// (plain umount when /etc/fstab allows it, otherwise sudo -A umount with the graphical password window).
bool is_cifs(const std::string &mount_point);
void cifs_unmount(const std::string &mount_point, GtkWindow *parent, std::function<void()> done);

// The saved servers for the command palette: name and address. Never waits for the keyring and never asks to
// unlock it: the first time the list is read aside and `ready` is called (main thread) when it is there.
struct Server { std::string name, url; };
std::vector<Server> servers(std::function<void()> ready);
// Connects to a saved server as the Connect button of the window does (its saved password, SMB through the kernel);
// false: no such server.
bool connect_saved(const std::string &name, GtkWindow *parent,
                   std::function<void(const std::string &url, const std::string &password)> connect);

// A password of OpusFM in the system keyring (other features: e.g. "torrent"). false / "" without libsecret.
bool secret_store(const std::string &name, const std::string &password);
std::string secret_lookup(const std::string &name);
bool has_keyring();

}  // namespace connections
