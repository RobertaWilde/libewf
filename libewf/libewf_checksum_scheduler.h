/*
 * Chunk checksum scheduler
 *
 * Copyright (C) 2006-2026, Joachim Metz <joachim.metz@gmail.com>
 *
 * Refer to AUTHORS for acknowledgements.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#if !defined( _LIBEWF_CHECKSUM_SCHEDULER_H )
#define _LIBEWF_CHECKSUM_SCHEDULER_H

#include <common.h>
#include <types.h>

#include "libewf_libcerror.h"

#if defined( __cplusplus )
extern "C" {
#endif

typedef struct libewf_checksum_scheduler libewf_checksum_scheduler_t;
typedef struct libewf_checksum_job libewf_checksum_job_t;

/* Determines the default number of checksum worker threads
 * Returns the number of available processor cores, capped at 16
 */
int libewf_checksum_scheduler_get_default_number_of_threads(
     void );

/* Initializes the checksum scheduler
 *
 * number_of_threads values:
 * - 0: no worker threads, jobs are calculated inline when submitted
 * - negative: use the default number of worker threads
 * - positive: create a pool with that many worker threads
 *
 * Returns 1 if successful or -1 on error
 */
int libewf_checksum_scheduler_initialize(
     libewf_checksum_scheduler_t **scheduler,
     int number_of_threads,
     libcerror_error_t **error );

/* Frees the checksum scheduler
 *
 * Stops the worker threads after all queued jobs have been processed.
 * All jobs must have been waited for and freed by the caller.
 * Returns 1 if successful or -1 on error
 */
int libewf_checksum_scheduler_free(
     libewf_checksum_scheduler_t **scheduler,
     libcerror_error_t **error );

/* Submits an Adler-32 checksum job
 *
 * The checksum is calculated with initial_value as the Adler-32 seed
 * (EWF uses the seed 1). If copy_buffer is non-zero the scheduler keeps
 * a private copy of the buffer; otherwise the caller must keep the buffer
 * valid until the job has completed.
 *
 * Returns 1 if successful or -1 on error
 */
int libewf_checksum_scheduler_submit_adler32(
     libewf_checksum_scheduler_t *scheduler,
     const uint8_t *buffer,
     size_t size,
     uint32_t initial_value,
     uint8_t copy_buffer,
     libewf_checksum_job_t **job,
     libcerror_error_t **error );

/* Waits for a checksum job to complete and retrieves the checksum value
 * Returns 1 if the checksum was calculated successfully or -1 on error
 */
int libewf_checksum_job_wait(
     libewf_checksum_job_t *job,
     uint32_t *checksum_value,
     libcerror_error_t **error );

/* Frees a checksum job
 * Returns 1 if successful or -1 on error
 */
int libewf_checksum_job_free(
     libewf_checksum_job_t **job,
     libcerror_error_t **error );

/* Retrieves the number of worker threads
 * Returns 1 if successful or -1 on error
 */
int libewf_checksum_scheduler_get_number_of_worker_threads(
     libewf_checksum_scheduler_t *scheduler,
     int *number_of_worker_threads,
     libcerror_error_t **error );

/* Retrieves the number of submitted checksum jobs
 * Returns 1 if successful or -1 on error
 */
int libewf_checksum_scheduler_get_number_of_jobs(
     libewf_checksum_scheduler_t *scheduler,
     uint64_t *number_of_jobs,
     libcerror_error_t **error );

/* Retrieves the total number of checksummed bytes
 * Returns 1 if successful or -1 on error
 */
int libewf_checksum_scheduler_get_number_of_bytes(
     libewf_checksum_scheduler_t *scheduler,
     uint64_t *number_of_bytes,
     libcerror_error_t **error );

#if defined( __cplusplus )
}
#endif

#endif /* !defined( _LIBEWF_CHECKSUM_SCHEDULER_H ) */
