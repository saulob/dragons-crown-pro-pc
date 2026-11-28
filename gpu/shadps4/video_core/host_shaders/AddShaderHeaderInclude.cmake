# SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
# SPDX-License-Identifier: GPL-2.0-or-later

file(READ "${HEADER_FILE}" HEADER_CONTENT)
string(REPLACE "#pragma once" "#pragma once\n#include <cstdint>" HEADER_CONTENT "${HEADER_CONTENT}")
# dcp: the Vulkan 1.1 target of the same shader, for the 1.2 and 1.1 compatibility profiles.
if(DEFINED COMPAT_HEADER)
    string(APPEND HEADER_CONTENT "\n#include \"${COMPAT_HEADER}\"\n")
endif()
file(WRITE "${HEADER_FILE}" "${HEADER_CONTENT}")
