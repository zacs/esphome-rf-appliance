/** @file
    Stand-in for rtl_433's compat_time.h, for the vendored DSP files (see RTL433_UPSTREAM.md).

    pulse_data.h declares a loader that takes a struct timeval. POSIX and newlib both provide it here.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef INCLUDE_COMPAT_TIME_H_
#define INCLUDE_COMPAT_TIME_H_

#include <sys/time.h>

#endif /* INCLUDE_COMPAT_TIME_H_ */
