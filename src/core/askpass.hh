// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 Miroslav Klika
// askpass – the program with the password window of OpusFM (for sudo -A, ssh and git).
#pragma once

#include <string>

namespace askpass {

// The path of opusfm-askpass: from PATH, else beside the running opusfm (a build not installed); "" when it is not there.
std::string program();

}  // namespace askpass
