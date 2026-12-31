/** \file output.h
 *  \brief Isolate partial downloads and publish only complete, unclaimed files.
 */
#pragma once

#include "jobs.h"

/** \brief Allocate or reopen the job's private folder inside the destination. */
bool output_prepare(job &j);

/** \brief Record the actual post-merge filename. Never accept a path outside staging. */
void output_received(job &j, const char *path);

/** \brief Publish without replacing any file. On conflict keep the staged bytes
 * and fill suggested_name. A custom name must be a single filename. */
bool output_save(job &j, const char *name = nullptr);

/** \brief Remove only this job's private files, never a published destination. */
void output_discard(job &j);
