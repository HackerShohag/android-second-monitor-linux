/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
#ifndef LOG_H
#define LOG_H

#include <stdio.h>

extern int g_verbose;

#define log_err(fmt, ...)  fprintf(stderr, "error: " fmt "\n", ##__VA_ARGS__)
#define log_info(fmt, ...) fprintf(stderr, fmt "\n", ##__VA_ARGS__)
#define log_dbg(fmt, ...)  do { if (g_verbose) fprintf(stderr, "debug: " fmt "\n", ##__VA_ARGS__); } while (0)

#endif
