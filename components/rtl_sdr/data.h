/** @file
    Stand-in for rtl_433's data.h, for the vendored DSP files (see RTL433_UPSTREAM.md).

    pulse_data.h declares a printer that returns rtl_433's data_t. This port does not build that printer, so an
    opaque type is enough.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef INCLUDE_DATA_H_
#define INCLUDE_DATA_H_

typedef struct data data_t;

#endif /* INCLUDE_DATA_H_ */
