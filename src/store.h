/**
 * \file store.h
 * \brief Plain-text state on disk: settings and the queue.
 *
 * Files live in ~/.config/dlmanager. Tab-separated text, no library needed.
 * Only the manager thread writes the queue; settings are written from the
 * window thread when the user saves the settings dialog.
 */
#ifndef DL_STORE_H
#define DL_STORE_H

#include <stdbool.h>
#include <stddef.h>

#include "jobs.h"

/** Fill a path inside the config directory, creating the directory. */
bool store_path(const char *name, char *out, size_t cap);

void store_settings_load(dl_settings *s);
void store_settings_save(const dl_settings *s);

/** Read the queue. Interrupted jobs come back paused, not running. */
void store_queue_load(job_list *list);

/** Write the queue atomically (temp file, then rename). */
void store_queue_save(const job_list *list);

#endif /* DL_STORE_H */
