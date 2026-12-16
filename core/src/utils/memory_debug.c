/**
 * @file memory_debug.c
 * @brief Implementation of memory debugging and validation utilities
 *
 * This module provides runtime tools for tracking memory allocations,
 * detecting memory corruption, validating pointers, and identifying memory leaks.
 * It can be used alongside Valgrind for comprehensive memory safety analysis.
 */

#include "../../core/include/scopemux/memory_debug.h"
#include "../../core/include/scopemux/logging.h"
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// File-local conditional logging toggle for memory debug output
static const int MEMORY_DEBUG_LOGGING = 1;
// Define the canary pattern for detecting buffer overflows
#define CANARY_PATTERN 0xCACA5E5E
#define CANARY_SIZE 8
#define MAX_TRACKED_ALLOCATIONS 1000000 // Increased from 10000 to 1M
#define MAX_TAG_LENGTH 32

// Configuration flags - enabled by default
static bool tracking_enabled = true;
static bool bounds_check_enabled = true;
static bool leak_detection_enabled = true;
static bool initialized = false;

// Mutex for thread safety
static pthread_mutex_t memory_debug_mutex = PTHREAD_MUTEX_INITIALIZER;

// Allocation tracking structure
typedef struct {
  void *ptr;
  size_t size;
  const char *file;
  int line;
  char tag[MAX_TAG_LENGTH];
  bool freed;
} AllocationInfo;

// Allocation tracking state
static AllocationInfo allocations[MAX_TRACKED_ALLOCATIONS];
static size_t allocation_count = 0;
static size_t total_allocated = 0;
static size_t peak_allocated = 0;
static size_t allocation_count_total = 0;

void memory_debug_configure(bool enable_tracking, bool enable_bounds_check,
                            bool enable_leak_detection) {
  pthread_mutex_lock(&memory_debug_mutex);
  tracking_enabled = enable_tracking;
  bounds_check_enabled = enable_bounds_check;
  leak_detection_enabled = enable_leak_detection;
  pthread_mutex_unlock(&memory_debug_mutex);
}

void memory_debug_init(void) {
  pthread_mutex_lock(&memory_debug_mutex);
  if (!initialized) {
    memset(allocations, 0, sizeof(allocations));
    allocation_count = 0;
    total_allocated = 0;
    peak_allocated = 0;
    allocation_count_total = 0;
    initialized = true;
  }
  pthread_mutex_unlock(&memory_debug_mutex);

  if (MEMORY_DEBUG_LOGGING) {
    log_info("Memory debugger initialized (tracking=%d, bounds_check=%d, leak_detection=%d)",
             tracking_enabled, bounds_check_enabled, leak_detection_enabled);
  }
}

void memory_debug_cleanup(void) {
  pthread_mutex_lock(&memory_debug_mutex);

  if (leak_detection_enabled) {
    size_t leaks = 0;
    size_t leak_bytes = 0;
    size_t leak_samples_logged = 0;
    const size_t max_leak_samples = 10;

    for (size_t i = 0; i < allocation_count; i++) {
      if (!allocations[i].freed) {
        leaks++;
        leak_bytes += allocations[i].size;
        if (MEMORY_DEBUG_LOGGING && leak_samples_logged < max_leak_samples) {
          log_error("MEMORY LEAK: %zu bytes at %p allocated in %s:%d [%s]", allocations[i].size,
                    allocations[i].ptr, SAFE_STR(allocations[i].file), allocations[i].line,
                    SAFE_STR(allocations[i].tag));
          leak_samples_logged++;
        }
      }
    }

    if (leaks > 0) {
      if (MEMORY_DEBUG_LOGGING) {
        if (leaks > max_leak_samples) {
          log_error("MEMORY LEAK: showing %zu of %zu leaked allocations", max_leak_samples, leaks);
        }
        log_error("Memory leak summary: %zu leaks, %zu bytes total", leaks, leak_bytes);
      }
    } else {
      if (MEMORY_DEBUG_LOGGING) {
        log_info("No memory leaks detected");
      }
    }
  }

  if (tracking_enabled) {
    if (MEMORY_DEBUG_LOGGING) {
      log_info("Memory tracking summary:");
      log_info("  Peak memory usage: %zu bytes", peak_allocated);
      log_info("  Total allocations: %zu", allocation_count_total);
    }
  }

  initialized = false;
  pthread_mutex_unlock(&memory_debug_mutex);
}

void memory_debug_track(void *ptr, size_t size, const char *file, int line, const char *tag) {
  if (!tracking_enabled || !initialized || !ptr) {
    return;
  }

  pthread_mutex_lock(&memory_debug_mutex);

  // Find an empty slot or grow the array if needed
  size_t index = allocation_count;
  if (index >= MAX_TRACKED_ALLOCATIONS) {
    if (MEMORY_DEBUG_LOGGING) {
      log_error("Maximum tracked allocations (%d) exceeded; memory tracking will be incomplete",
                MAX_TRACKED_ALLOCATIONS);
    }
    pthread_mutex_unlock(&memory_debug_mutex);
    return;
  }

  allocations[index].ptr = ptr;
  allocations[index].size = size;
  allocations[index].file = file;
  allocations[index].line = line;
  allocations[index].freed = false;

  if (tag) {
    strncpy(allocations[index].tag, tag, MAX_TAG_LENGTH - 1);
    allocations[index].tag[MAX_TAG_LENGTH - 1] = '\0';
  } else {
    strcpy(allocations[index].tag, "unknown");
  }

  allocation_count++;
  allocation_count_total++;
  total_allocated += size;

  if (total_allocated > peak_allocated) {
    peak_allocated = total_allocated;
  }

  pthread_mutex_unlock(&memory_debug_mutex);
}

void memory_debug_untrack(void *ptr, const char *file, int line) {
  if (!tracking_enabled || !initialized || !ptr) {
    return;
  }

  pthread_mutex_lock(&memory_debug_mutex);

  bool found = false;
  for (size_t i = 0; i < allocation_count; i++) {
    if (allocations[i].ptr == ptr && !allocations[i].freed) {
      allocations[i].freed = true;
      total_allocated -= allocations[i].size;
      found = true;
      break;
    }
  }

  if (!found) {
    if (MEMORY_DEBUG_LOGGING) {
      log_error("Attempt to free untracked memory at %p in %s:%d", ptr, SAFE_STR(file), line);
    }
  }

  pthread_mutex_unlock(&memory_debug_mutex);
}

bool memory_debug_is_valid_ptr(const void *ptr) {
  if (!tracking_enabled || !initialized || !ptr) {
    // Cannot validate when tracking is disabled
    return true;
  }

  pthread_mutex_lock(&memory_debug_mutex);

  bool valid = false;
  for (size_t i = 0; i < allocation_count; i++) {
    if (allocations[i].ptr == ptr && !allocations[i].freed) {
      valid = true;
      break;
    }

    // Check if pointer is within a valid allocation's range
    if (bounds_check_enabled && !allocations[i].freed &&
        memory_debug_ptr_in_range(ptr, allocations[i].ptr, allocations[i].size)) {
      valid = true;
      break;
    }
  }

  pthread_mutex_unlock(&memory_debug_mutex);
  return valid;
}

bool memory_debug_ptr_in_range(const void *ptr, const void *start, size_t size) {
  const char *p = (const char *)ptr;
  const char *s = (const char *)start;
  return (p >= s && p < (s + size));
}

void memory_debug_print_stats(void) {
  if (!tracking_enabled || !initialized) {
    if (MEMORY_DEBUG_LOGGING) {
      log_info("Memory tracking not enabled");
    }
    return;
  }

  pthread_mutex_lock(&memory_debug_mutex);

  size_t active_allocations = 0;
  for (size_t i = 0; i < allocation_count; i++) {
    if (!allocations[i].freed) {
      active_allocations++;
    }
  }

  if (MEMORY_DEBUG_LOGGING) {
    log_info("Memory tracking statistics:");
    log_info("  Current allocations: %zu (%zu bytes)", active_allocations, total_allocated);
    log_info("  Peak memory usage: %zu bytes", peak_allocated);
    log_info("  Total allocations: %zu", allocation_count_total);
  }

  pthread_mutex_unlock(&memory_debug_mutex);
}

void memory_debug_dump_allocations(void) {
  if (!tracking_enabled || !initialized) {
    if (MEMORY_DEBUG_LOGGING) {
      log_info("Memory tracking not enabled");
    }
    return;
  }

  pthread_mutex_lock(&memory_debug_mutex);

  size_t active_allocations = 0;
  size_t sampled_allocations = 0;
  const size_t max_samples = 10;

  if (MEMORY_DEBUG_LOGGING) {
    log_info("Current active allocations:");
  }
  for (size_t i = 0; i < allocation_count; i++) {
    if (!allocations[i].freed) {
      active_allocations++;
      if (MEMORY_DEBUG_LOGGING && sampled_allocations < max_samples) {
        log_info("  %p: %zu bytes [%s] at %s:%d", allocations[i].ptr, allocations[i].size,
                 SAFE_STR(allocations[i].tag), SAFE_STR(allocations[i].file), allocations[i].line);
        sampled_allocations++;
      }
    }
  }

  if (MEMORY_DEBUG_LOGGING && active_allocations > max_samples) {
    log_info("  showing %zu of %zu active allocations", max_samples, active_allocations);
  }

  pthread_mutex_unlock(&memory_debug_mutex);
}

void memory_debug_set_canary(void *ptr, size_t size) {
  if (!bounds_check_enabled || !initialized || !ptr) {
    return;
  }

  // Set canary pattern at end of allocation
  uint32_t *canary_ptr = (uint32_t *)((char *)ptr + size);
  canary_ptr[0] = CANARY_PATTERN;
  canary_ptr[1] = CANARY_PATTERN;
}

bool memory_debug_check_canary(void *ptr, size_t size) {
  if (!bounds_check_enabled || !initialized || !ptr) {
    return true;
  }

  // Check canary pattern at end of allocation
  uint32_t *canary_ptr = (uint32_t *)((char *)ptr + size);
  return (canary_ptr[0] == CANARY_PATTERN && canary_ptr[1] == CANARY_PATTERN);
}

bool memory_debug_check_corruption(void *ptr) {
  if (!tracking_enabled || !bounds_check_enabled || !initialized || !ptr) {
    return true;
  }

  pthread_mutex_lock(&memory_debug_mutex);

  bool valid = true;
  size_t size = 0;
  bool found = false;

  // Find the allocation info for this pointer
  for (size_t i = 0; i < allocation_count; i++) {
    if (allocations[i].ptr == ptr && !allocations[i].freed) {
      size = allocations[i].size;
      found = true;
      break;
    }
  }

  if (found) {
    // Check the canary pattern
    valid = memory_debug_check_canary(ptr, size);
    if (!valid) {
      if (MEMORY_DEBUG_LOGGING) {
        log_error("Memory corruption detected: buffer overflow at %p", ptr);
      }
    }
  } else {
    valid = false;
    if (MEMORY_DEBUG_LOGGING) {
      log_error("Memory corruption check failed: %p is not a tracked allocation", ptr);
    }
  }

  pthread_mutex_unlock(&memory_debug_mutex);
  return valid;
}

// Memory allocation wrappers

void *memory_debug_malloc(size_t size, const char *file, int line, const char *tag) {
  // Tracking and bounds checks only apply once memory_debug_init has run.
  // Without initialization the wrapper behaves like plain malloc so callers
  // that never initialize the debugger do not pay for canary padding or
  // untracked-free warnings.
  bool bounds_active = bounds_check_enabled && initialized;
  size_t alloc_size = size;
  if (bounds_active) {
    alloc_size += CANARY_SIZE; // Add space for canary
  }

  void *ptr = malloc(alloc_size);
  if (!ptr) {
    if (MEMORY_DEBUG_LOGGING) {
      log_error("malloc failed for %zu bytes at %s:%d", size, SAFE_STR(file), line);
    }
    return NULL;
  }

  if (bounds_active) {
    memory_debug_set_canary(ptr, size);
  }

  memory_debug_track(ptr, size, file, line, tag);
  return ptr;
}

void *memory_debug_calloc(size_t nmemb, size_t size, const char *file, int line, const char *tag) {
  size_t total_size = nmemb * size;
  bool bounds_active = bounds_check_enabled && initialized;
  size_t alloc_size = total_size;
  if (bounds_active) {
    alloc_size += CANARY_SIZE; // Add space for canary
  }

  void *ptr = calloc(1, alloc_size); // Use calloc(1, size) to handle overflow checking
  if (!ptr) {
    if (MEMORY_DEBUG_LOGGING) {
      log_error("calloc failed for %zu elements of %zu bytes at %s:%d", nmemb, size, SAFE_STR(file),
                line);
    }
    return NULL;
  }

  if (bounds_active) {
    memory_debug_set_canary(ptr, total_size);
  }

  memory_debug_track(ptr, total_size, file, line, tag);
  return ptr;
}

void *memory_debug_realloc(void *ptr, size_t size, const char *file, int line, const char *tag) {
  if (!ptr) {
    // If ptr is NULL, realloc behaves like malloc
    return memory_debug_malloc(size, file, line, tag);
  }
  if (!tracking_enabled || !initialized) {
    return realloc(ptr, size);
  }

  // Check if this is an untracked pointer
  bool was_tracked = false;
  size_t old_size = 0;

  pthread_mutex_lock(&memory_debug_mutex);
  for (size_t i = 0; i < allocation_count; i++) {
    if (allocations[i].ptr == ptr && !allocations[i].freed) {
      was_tracked = true;
      old_size = allocations[i].size;
      break;
    }
  }
  pthread_mutex_unlock(&memory_debug_mutex);

  if (!was_tracked) {
    // This is an untracked pointer - we can't safely determine its size
    // So we'll use standard realloc and track the result
    void *new_ptr = realloc(ptr, size);
    if (!new_ptr) {
      if (MEMORY_DEBUG_LOGGING) {
        log_error("realloc failed for untracked pointer at %s:%d", SAFE_STR(file), line);
      }
      return NULL;
    }
    memory_debug_track(new_ptr, size, file, line, tag);
    return new_ptr;
  }

  // Untrack the old allocation
  memory_debug_untrack(ptr, file, line);

  size_t alloc_size = size;
  if (bounds_check_enabled) {
    alloc_size += CANARY_SIZE;
  }

  void *new_ptr = realloc(ptr, alloc_size);
  if (!new_ptr) {
    if (MEMORY_DEBUG_LOGGING) {
      log_error("realloc failed for %zu bytes at %s:%d", size, SAFE_STR(file), line);
      // Re-track the old allocation since realloc failed
      memory_debug_track(ptr, old_size, file, line, tag);
      return NULL;
    }
  }

  if (bounds_check_enabled) {
    memory_debug_set_canary(new_ptr, size);
  }

  memory_debug_track(new_ptr, size, file, line, tag);
  return new_ptr;
}

void memory_debug_free(void *ptr, const char *file, int line) {
  if (!ptr) {
    return; // Free of NULL is a no-op
  }
  if (!tracking_enabled || !initialized) {
    free(ptr);
    return;
  }

  // Check if this is an untracked pointer
  bool was_tracked = false;

  pthread_mutex_lock(&memory_debug_mutex);
  for (size_t i = 0; i < allocation_count; i++) {
    if (allocations[i].ptr == ptr && !allocations[i].freed) {
      was_tracked = true;
      break;
    }
  }
  pthread_mutex_unlock(&memory_debug_mutex);

  if (!was_tracked) {
    if (MEMORY_DEBUG_LOGGING) {
      // Library-owned pointers are not tracked; this is diagnostic detail, not
      // a warning, and is off by default at the production log level.
      log_debug("Attempt to free untracked memory at %p in %s:%d - this may be a "
                "library-allocated pointer",
                ptr, SAFE_STR(file), line);
    }
    free(ptr); // Free it anyway since it might be from a library
    return;
  }

  memory_debug_untrack(ptr, file, line);
  free(ptr);
}

char *memory_debug_strdup(const char *s, const char *file, int line, const char *tag) {
  if (!s) {
    return NULL;
  }

  size_t len = strlen(s) + 1;
  char *dup = memory_debug_malloc(len, file, line, tag);
  if (dup) {
    memcpy(dup, s, len);
  }
  return dup;
}

char *memory_debug_strndup(const char *s, size_t n, const char *file, int line, const char *tag) {
  if (!s) {
    return NULL;
  }
  size_t actual = 0;
  while (actual < n && s[actual] != '\0') {
    actual++;
  }
  char *dup = memory_debug_malloc(actual + 1, file, line, tag);
  if (dup) {
    memcpy(dup, s, actual);
    dup[actual] = '\0';
  }
  return dup;
}
