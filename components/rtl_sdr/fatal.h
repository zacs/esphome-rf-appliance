/** @file
    Stand-in for rtl_433's fatal.h, for the vendored DSP files (see RTL433_UPSTREAM.md).

    Only the allocation warnings are used. They print the same text as upstream.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef INCLUDE_FATAL_H_
#define INCLUDE_FATAL_H_

#include <stdio.h>

#define WARN(msg) fprintf(stderr, "WARNING: %s\n", msg)
#define WARN_MALLOC(what) WARN("low memory? malloc() failed in " what)
#define WARN_CALLOC(what) WARN("low memory? calloc() failed in " what)

#endif /* INCLUDE_FATAL_H_ */
