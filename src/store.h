/**
 * \file store.h
 * \brief State on disk: settings.tsv and queue.bin.
 *
 * Files live in ~/.config/dlmanager. Settings are key/value TSV. The queue
 * is a small binary snapshot: magic "DLQB", version, count, then per job a
 * length-prefixed record (little-endian ints, length-prefixed strings).
 * The manager thread is the only writer of both files; it writes them from
 * its own tick when something changed and once during shutdown. The window
 * thread never touches the files.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "jobs.h"

/**
 * \brief Fill a path inside the config directory, creating the directory.
 *
 * \return false when HOME is unset; out is left untouched then
 */
bool store_path(const char *name, char *out, size_t cap);


/**
 * \brief Load settings from settings.tsv, keeping defaults for missing keys.
 *
 * Missing or unreadable files leave defaults in place; values are clamped.
 */
void store_settings_load(dl_settings *s);

/**
 * \brief Write settings.tsv in key/value tab-separated lines.
 */
void store_settings_save(const dl_settings *s);


/**
 * \brief Read queue.bin. Interrupted jobs come back paused, not running.
 *
 * A missing or corrupt file leaves an empty list (or the records read before
 * the damage). A legacy queue.tsv from older builds is migrated once, then
 * replaced by queue.bin and removed.
 */
void store_queue_load(job_list *list);

/**
 * \brief Write queue.bin atomically (temp file, then rename).
 *
 * Every record is length-prefixed, so any byte in a field is stored as is.
 */
void store_queue_save(const job_list *list);

