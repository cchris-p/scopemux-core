/**
 * @file logging.c
 * @brief Implementation of logging utilities for ScopeMux
 *
 * This module provides utilities for logging messages at different
 * levels (debug, info, warning, error). Output goes through an optional
 * host handler (for routing into a logging subscriber), a configured log
 * file, or stderr.
 */

#include "../../core/include/scopemux/logging.h"
#include <assert.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// Current log level. Production defaults to warnings and errors so ordinary
// parsing does not emit per-node trace output.
static LogLevel current_log_level = LOG_WARNING;

// Log file
static FILE *log_file = NULL;

// Optional host handler. When set, formatted messages are delivered to the
// handler instead of being written directly to stderr or the log file.
static LogHandler log_handler = NULL;

static const char *level_label(LogLevel level) {
  switch (level) {
  case LOG_DEBUG:
    return "DEBUG";
  case LOG_INFO:
    return "INFO";
  case LOG_WARNING:
    return "WARNING";
  case LOG_ERROR:
    return "ERROR";
  default:
    return "UNKNOWN";
  }
}

static void emit_message(LogLevel level, const char *format, va_list args) {
  LogHandler handler = log_handler;
  if (handler != NULL) {
    va_list measure_args;
    va_copy(measure_args, args);
    int needed = vsnprintf(NULL, 0, format, measure_args);
    va_end(measure_args);
    if (needed < 0) {
      return;
    }

    char stack_buffer[1024];
    size_t buffer_len = (size_t)needed + 1;
    char *buffer = stack_buffer;
    if (buffer_len > sizeof(stack_buffer)) {
      buffer = (char *)malloc(buffer_len);
      if (buffer == NULL) {
        return;
      }
    }
    vsnprintf(buffer, buffer_len, format, args);
    handler(level, buffer);
    if (buffer != stack_buffer) {
      free(buffer);
    }
    return;
  }

  time_t now;
  time(&now);
  struct tm *local_time = localtime(&now);
  char time_str[20];
  strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", local_time);

  FILE *output = (log_file != NULL) ? log_file : stderr;
  fprintf(output, "[%s] [%s] ", time_str, level_label(level));
  vfprintf(output, format, args);
  fprintf(output, "\n");
  fflush(output);
}

/**
 * @brief Initialize the logging system
 *
 * @param level Initial log level
 * @param log_path Path to log file (NULL for stderr)
 * @return bool True on success, false on failure
 */
bool log_init(LogLevel level, const char *log_path) {
  current_log_level = level;

  if (log_path != NULL) {
    if (log_file != NULL) {
      fclose(log_file);
      log_file = NULL;
    }
    log_file = fopen(log_path, "a");
    if (log_file == NULL) {
      fprintf(stderr, "Failed to open log file: %s\n", log_path);
      return false;
    }
  }

  return true;
}

/**
 * @brief Clean up the logging system
 */
void log_cleanup(void) {
  if (log_file != NULL) {
    fclose(log_file);
    log_file = NULL;
  }
}

/**
 * @brief Set the current log level
 *
 * @param level New log level
 */
void log_set_level(LogLevel level) { current_log_level = level; }

/**
 * @brief Set the host log handler.
 *
 * Passing NULL restores direct stderr/file output.
 *
 * @param handler Handler callback, or NULL to restore default output
 */
void log_set_handler(LogHandler handler) { log_handler = handler; }

/**
 * @brief Log a message at the specified level
 *
 * @param level Log level
 * @param format Format string
 * @param ... Additional arguments
 */
void log_message(LogLevel level, const char *format, ...) {
  if (level < current_log_level || level == LOG_NONE) {
    return;
  }

  va_list args;
  va_start(args, format);
  emit_message(level, format, args);
  va_end(args);
}

/**
 * @brief Log a debug message
 *
 * @param format Format string
 * @param ... Additional arguments
 */
void log_debug(const char *format, ...) {
  if (LOG_DEBUG < current_log_level) {
    return;
  }

  va_list args;
  va_start(args, format);
  emit_message(LOG_DEBUG, format, args);
  va_end(args);
}

/**
 * @brief Log an info message
 *
 * @param format Format string
 * @param ... Additional arguments
 */
void log_info(const char *format, ...) {
  if (LOG_INFO < current_log_level) {
    return;
  }

  va_list args;
  va_start(args, format);
  emit_message(LOG_INFO, format, args);
  va_end(args);
}

/**
 * @brief Log a warning message
 *
 * @param format Format string
 * @param ... Additional arguments
 */
void log_warning(const char *format, ...) {
  if (LOG_WARNING < current_log_level) {
    return;
  }

  va_list args;
  va_start(args, format);
  emit_message(LOG_WARNING, format, args);
  va_end(args);
}

/**
 * @brief Log an error message
 *
 * @param format Format string
 * @param ... Additional arguments
 */
void log_error(const char *format, ...) {
  if (LOG_ERROR < current_log_level) {
    return;
  }

  va_list args;
  va_start(args, format);
  emit_message(LOG_ERROR, format, args);
  va_end(args);
}
