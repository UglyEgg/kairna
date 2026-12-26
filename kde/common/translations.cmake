# SPDX-FileCopyrightText: 2026 Richard Majewski <uglyegg@entropy.quest>
# SPDX-License-Identifier: GPL-3.0-or-later
# Each component can be built separately from the same source tree.
if(IS_DIRECTORY "${CMAKE_CURRENT_LIST_DIR}/../../po" AND NOT KF_SKIP_PO_PROCESSING)
    find_package(Gettext REQUIRED)
    ki18n_install("${CMAKE_CURRENT_LIST_DIR}/../../po")
endif()
