// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdio>
#define ANDROID_LOG_VERBOSE 2
#define ANDROID_LOG_DEBUG 3
#define ANDROID_LOG_INFO 4
#define ANDROID_LOG_WARN 5
#define ANDROID_LOG_ERROR 6
#define __android_log_print(level, tag, ...) ((level) >= ANDROID_LOG_WARN ? (std::fprintf(stderr, __VA_ARGS__), std::fputc('\n', stderr)) : 0)
