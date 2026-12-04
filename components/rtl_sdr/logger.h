/** @file
    Stand-in for rtl_433's logger.h, for the vendored DSP files (see RTL433_UPSTREAM.md).

    The vendored code only logs filter set-up notices and, at high verbosity, level histograms. The hub never
    raises the verbosity, and rtl_433's log routing is not part of this port, so the log calls compile to
    nothing. The level values match upstream, because the vendored code compares against them.

    SPDX-License-Identifier: GPL-2.0-or-later
*/

#ifndef INCLUDE_LOGGER_H_
#define INCLUDE_LOGGER_H_

typedef enum log_level {
    LOG_FATAL    = 1,
    LOG_CRITICAL = 2,
    LOG_ERROR    = 3,
    LOG_WARNING  = 4,
    LOG_NOTICE   = 5,
    LOG_INFO     = 6,
    LOG_DEBUG    = 7,
    LOG_TRACE    = 8,
} log_level_t;

static inline void print_log(log_level_t level, char const *src, char const *msg)
{
    (void)level;
    (void)src;
    (void)msg;
}

static inline void print_logf(log_level_t level, char const *src, char const *fmt, ...)
{
    (void)level;
    (void)src;
    (void)fmt;
}

#endif /* INCLUDE_LOGGER_H_ */
