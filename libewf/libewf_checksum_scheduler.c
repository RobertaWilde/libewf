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
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <common.h>
#include <memory.h>
#include <types.h>

#if defined( HAVE_UNISTD_H )
#include <unistd.h>
#endif

#if defined( HAVE_PTHREAD_H )
#include <pthread.h>
#endif

#include "libewf_checksum.h"
#include "libewf_checksum_scheduler.h"
#include "libewf_libcerror.h"

#if defined( HAVE_PTHREAD_H )

struct libewf_checksum_job
{
	/* The completion mutex
	 */
	pthread_mutex_t mutex;

	/* The completion condition
	 */
	pthread_cond_t condition;

	/* The buffer to calculate the checksum over
	 */
	const uint8_t *buffer;

	/* A private copy of the buffer, if the job owns its buffer
	 */
	uint8_t *owned_buffer;

	/* The size of the buffer
	 */
	size_t size;

	/* The Adler-32 initial value (seed)
	 */
	uint32_t initial_value;

	/* The calculated checksum value
	 */
	uint32_t checksum_value;

	/* The calculation result: 1 if successful or -1 on error
	 */
	int calculation_result;

	/* Value to indicate the job has completed
	 */
	uint8_t completed;

	/* The next job in the scheduler queue
	 */
	struct libewf_checksum_job *next;
};

struct libewf_checksum_scheduler
{
	/* The number of worker threads
	 */
	int number_of_worker_threads;

	/* The worker threads array
	 */
	pthread_t *threads;

	/* The queue mutex
	 */
	pthread_mutex_t queue_mutex;

	/* The queue condition
	 */
	pthread_cond_t queue_condition;

	/* The queue head
	 */
	libewf_checksum_job_t *queue_head;

	/* The queue tail
	 */
	libewf_checksum_job_t *queue_tail;

	/* Value to indicate the scheduler is shutting down
	 */
	uint8_t shutdown;

	/* The number of submitted jobs
	 */
	uint64_t number_of_jobs;

	/* The total number of checksummed bytes
	 */
	uint64_t number_of_bytes;
};

#else

struct libewf_checksum_job
{
	/* The buffer to calculate the checksum over
	 */
	const uint8_t *buffer;

	/* A private copy of the buffer, if the job owns its buffer
	 */
	uint8_t *owned_buffer;

	/* The size of the buffer
	 */
	size_t size;

	/* The Adler-32 initial value (seed)
	 */
	uint32_t initial_value;

	/* The calculated checksum value
	 */
	uint32_t checksum_value;

	/* The calculation result: 1 if successful or -1 on error
	 */
	int calculation_result;

	/* Value to indicate the job has completed
	 */
	uint8_t completed;
};

struct libewf_checksum_scheduler
{
	/* The number of worker threads (always 0 without pthread support)
	 */
	int number_of_worker_threads;

	/* The number of submitted jobs
	 */
	uint64_t number_of_jobs;

	/* The total number of checksummed bytes
	 */
	uint64_t number_of_bytes;
};

#endif /* defined( HAVE_PTHREAD_H ) */

int libewf_checksum_scheduler_get_default_number_of_threads(
     void )
{
#if defined( HAVE_UNISTD_H )
	long number_of_processors = sysconf( _SC_NPROCESSORS_ONLN );

	if( number_of_processors < 1 )
	{
		number_of_processors = 1;
	}
	if( number_of_processors > 16 )
	{
		number_of_processors = 16;
	}
	return( (int) number_of_processors );
#else
	return( 1 );
#endif
}

#if defined( HAVE_PTHREAD_H )

/* Worker thread that processes checksum jobs from the scheduler queue
 */
static void * libewf_checksum_scheduler_worker(
              void *arguments )
{
	libewf_checksum_scheduler_t *scheduler = NULL;
	libewf_checksum_job_t *job              = NULL;
	libcerror_error_t *error                = NULL;

	scheduler = (libewf_checksum_scheduler_t *) arguments;

	while( 1 )
	{
		pthread_mutex_lock(
		 &( scheduler->queue_mutex ) );

		while( ( scheduler->queue_head == NULL )
		    && ( scheduler->shutdown == 0 ) )
		{
			pthread_cond_wait(
			 &( scheduler->queue_condition ),
			 &( scheduler->queue_mutex ) );
		}
		job = scheduler->queue_head;

		if( job != NULL )
		{
			scheduler->queue_head = job->next;

			if( scheduler->queue_head == NULL )
			{
				scheduler->queue_tail = NULL;
			}
			job->next = NULL;
		}
		pthread_mutex_unlock(
		 &( scheduler->queue_mutex ) );

		if( job == NULL )
		{
			break;
		}
		job->calculation_result = libewf_checksum_calculate_adler32(
		           &( job->checksum_value ),
		           job->buffer,
		           job->size,
		           job->initial_value,
		           &error );

		if( job->calculation_result != 1 )
		{
			if( error != NULL )
			{
				libcerror_error_free(
				 &error );
			}
			job->checksum_value = 0;
		}
		/* The checksum result is all that is needed afterwards; release
		 * a private payload copy as soon as it has been checksummed so
		 * that a long deferred acquisition does not retain one buffer
		 * per chunk until finalization.
		 */
		if( job->owned_buffer != NULL )
		{
			memory_free(
			 job->owned_buffer );

			job->owned_buffer = NULL;
			job->buffer       = NULL;
		}
		pthread_mutex_lock(
		 &( job->mutex ) );

		job->completed = 1;

		pthread_cond_broadcast(
		 &( job->condition ) );

		pthread_mutex_unlock(
		 &( job->mutex ) );
	}
	return( NULL );
}

#endif /* defined( HAVE_PTHREAD_H ) */

int libewf_checksum_scheduler_initialize(
     libewf_checksum_scheduler_t **scheduler,
     int number_of_threads,
     libcerror_error_t **error )
{
	libewf_checksum_scheduler_t *internal_scheduler = NULL;
	static char *function                           = "libewf_checksum_scheduler_initialize";
	int thread_iterator                             = 0;
	int pthread_result                              = 0;

	if( scheduler == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_ARGUMENTS,
		 LIBCERROR_ARGUMENT_ERROR_INVALID_VALUE,
		 "%s: invalid scheduler.",
		 function );

		return( -1 );
	}
	if( *scheduler != NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_RUNTIME,
		 LIBCERROR_RUNTIME_ERROR_VALUE_ALREADY_SET,
		 "%s: invalid scheduler value already set.",
		 function );

		return( -1 );
	}
	if( number_of_threads < 0 )
	{
		number_of_threads = libewf_checksum_scheduler_get_default_number_of_threads();
	}
	if( number_of_threads > 64 )
	{
		number_of_threads = 64;
	}
	internal_scheduler = memory_allocate_structure(
	                     libewf_checksum_scheduler_t );

	if( internal_scheduler == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_MEMORY,
		 LIBCERROR_MEMORY_ERROR_INSUFFICIENT,
		 "%s: unable to create scheduler.",
		 function );

		goto on_error;
	}
	if( memory_set(
	     internal_scheduler,
	     0,
	     sizeof( libewf_checksum_scheduler_t ) ) == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_MEMORY,
		 LIBCERROR_MEMORY_ERROR_SET_FAILED,
		 "%s: unable to clear scheduler.",
		 function );

		memory_free(
		 internal_scheduler );

		return( -1 );
	}
	internal_scheduler->number_of_worker_threads = number_of_threads;

#if defined( HAVE_PTHREAD_H )
	if( number_of_threads > 0 )
	{
		if( pthread_mutex_init(
		     &( internal_scheduler->queue_mutex ),
		     NULL ) != 0 )
		{
			libcerror_error_set(
			 error,
			 LIBCERROR_ERROR_DOMAIN_RUNTIME,
			 LIBCERROR_RUNTIME_ERROR_INITIALIZE_FAILED,
			 "%s: unable to initialize queue mutex.",
			 function );

			goto on_error;
		}
		if( pthread_cond_init(
		     &( internal_scheduler->queue_condition ),
		     NULL ) != 0 )
		{
			libcerror_error_set(
			 error,
			 LIBCERROR_ERROR_DOMAIN_RUNTIME,
			 LIBCERROR_RUNTIME_ERROR_INITIALIZE_FAILED,
			 "%s: unable to initialize queue condition.",
			 function );

			pthread_mutex_destroy(
			 &( internal_scheduler->queue_mutex ) );

			goto on_error;
		}
		internal_scheduler->threads = (pthread_t *) memory_allocate(
		                                              sizeof( pthread_t ) * (size_t) number_of_threads );

		if( internal_scheduler->threads == NULL )
		{
			libcerror_error_set(
			 error,
			 LIBCERROR_ERROR_DOMAIN_MEMORY,
			 LIBCERROR_MEMORY_ERROR_INSUFFICIENT,
			 "%s: unable to create threads array.",
			 function );

			pthread_cond_destroy(
			 &( internal_scheduler->queue_condition ) );
			pthread_mutex_destroy(
			 &( internal_scheduler->queue_mutex ) );

			goto on_error;
		}
		for( thread_iterator = 0;
		     thread_iterator < number_of_threads;
		     thread_iterator++ )
		{
			pthread_result = pthread_create(
			                  &( internal_scheduler->threads[ thread_iterator ] ),
			                  NULL,
			                  libewf_checksum_scheduler_worker,
			                  internal_scheduler );

			if( pthread_result != 0 )
			{
				libcerror_error_set(
				 error,
				 LIBCERROR_ERROR_DOMAIN_RUNTIME,
				 LIBCERROR_RUNTIME_ERROR_INITIALIZE_FAILED,
				 "%s: unable to create worker thread: %d.",
				 function,
				 thread_iterator );

				internal_scheduler->shutdown = 1;

				pthread_cond_broadcast(
				 &( internal_scheduler->queue_condition ) );

				for( thread_iterator--;
				     thread_iterator >= 0;
				     thread_iterator-- )
				{
					pthread_join(
					 internal_scheduler->threads[ thread_iterator ],
					 NULL );
				}
				memory_free(
				 internal_scheduler->threads );

				pthread_cond_destroy(
				 &( internal_scheduler->queue_condition ) );
				pthread_mutex_destroy(
				 &( internal_scheduler->queue_mutex ) );

				goto on_error;
			}
		}
	}
#else
	/* Without pthread support the scheduler runs jobs inline.
	 */
	internal_scheduler->number_of_worker_threads = 0;
#endif /* defined( HAVE_PTHREAD_H ) */

	*scheduler = internal_scheduler;

	return( 1 );

on_error:
	if( internal_scheduler != NULL )
	{
		memory_free(
		 internal_scheduler );
	}
	return( -1 );
}

int libewf_checksum_scheduler_free(
     libewf_checksum_scheduler_t **scheduler,
     libcerror_error_t **error )
{
	static char *function = "libewf_checksum_scheduler_free";
	int thread_iterator   = 0;

	if( scheduler == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_ARGUMENTS,
		 LIBCERROR_ARGUMENT_ERROR_INVALID_VALUE,
		 "%s: invalid scheduler.",
		 function );

		return( -1 );
	}
	if( *scheduler == NULL )
	{
		return( 1 );
	}
#if defined( HAVE_PTHREAD_H )
	if( ( *scheduler )->number_of_worker_threads > 0 )
	{
		pthread_mutex_lock(
		 &( ( *scheduler )->queue_mutex ) );

		( *scheduler )->shutdown = 1;

		pthread_cond_broadcast(
		 &( ( *scheduler )->queue_condition ) );

		pthread_mutex_unlock(
		 &( ( *scheduler )->queue_mutex ) );

		for( thread_iterator = 0;
		     thread_iterator < ( *scheduler )->number_of_worker_threads;
		     thread_iterator++ )
		{
			pthread_join(
			 ( *scheduler )->threads[ thread_iterator ],
			 NULL );
		}
		memory_free(
		 ( *scheduler )->threads );

		pthread_cond_destroy(
		 &( ( *scheduler )->queue_condition ) );
		pthread_mutex_destroy(
		 &( ( *scheduler )->queue_mutex ) );
	}
#endif /* defined( HAVE_PTHREAD_H ) */
	memory_free(
	 *scheduler );

	*scheduler = NULL;

	return( 1 );
}

int libewf_checksum_scheduler_submit_adler32(
     libewf_checksum_scheduler_t *scheduler,
     const uint8_t *buffer,
     size_t size,
     uint32_t initial_value,
     uint8_t copy_buffer,
     libewf_checksum_job_t **job,
     libcerror_error_t **error )
{
	libewf_checksum_job_t *internal_job = NULL;
	static char *function                = "libewf_checksum_scheduler_submit_adler32";

	if( scheduler == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_ARGUMENTS,
		 LIBCERROR_ARGUMENT_ERROR_INVALID_VALUE,
		 "%s: invalid scheduler.",
		 function );

		return( -1 );
	}
	if( buffer == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_ARGUMENTS,
		 LIBCERROR_ARGUMENT_ERROR_INVALID_VALUE,
		 "%s: invalid buffer.",
		 function );

		return( -1 );
	}
	if( job == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_ARGUMENTS,
		 LIBCERROR_ARGUMENT_ERROR_INVALID_VALUE,
		 "%s: invalid job.",
		 function );

		return( -1 );
	}
	if( *job != NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_RUNTIME,
		 LIBCERROR_RUNTIME_ERROR_VALUE_ALREADY_SET,
		 "%s: invalid job value already set.",
		 function );

		return( -1 );
	}
	internal_job = memory_allocate_structure(
	               libewf_checksum_job_t );

	if( internal_job == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_MEMORY,
		 LIBCERROR_MEMORY_ERROR_INSUFFICIENT,
		 "%s: unable to create job.",
		 function );

		return( -1 );
	}
	if( memory_set(
	     internal_job,
	     0,
	     sizeof( libewf_checksum_job_t ) ) == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_MEMORY,
		 LIBCERROR_MEMORY_ERROR_SET_FAILED,
		 "%s: unable to clear job.",
		 function );

		memory_free(
		 internal_job );

		return( -1 );
	}
	internal_job->size          = size;
	internal_job->initial_value = initial_value;

	if( copy_buffer != 0 )
	{
		internal_job->owned_buffer = (uint8_t *) memory_allocate(
		                                          size > 0 ? size : 1 );

		if( internal_job->owned_buffer == NULL )
		{
			libcerror_error_set(
			 error,
			 LIBCERROR_ERROR_DOMAIN_MEMORY,
			 LIBCERROR_MEMORY_ERROR_INSUFFICIENT,
			 "%s: unable to allocate job buffer.",
			 function );

			memory_free(
			 internal_job );

			return( -1 );
		}
		if( size > 0 )
	{
			if( memory_copy(
			     internal_job->owned_buffer,
			     buffer,
			     size ) == NULL )
			{
				libcerror_error_set(
				 error,
				 LIBCERROR_ERROR_DOMAIN_MEMORY,
				 LIBCERROR_MEMORY_ERROR_COPY_FAILED,
				 "%s: unable to copy job buffer.",
				 function );

				memory_free(
				 internal_job->owned_buffer );
				memory_free(
				 internal_job );

				return( -1 );
			}
		}
		internal_job->buffer = internal_job->owned_buffer;
	}
	else
	{
		internal_job->buffer = buffer;
	}
#if defined( HAVE_PTHREAD_H )
	if( pthread_mutex_init(
	     &( internal_job->mutex ),
	     NULL ) != 0 )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_RUNTIME,
		 LIBCERROR_RUNTIME_ERROR_INITIALIZE_FAILED,
		 "%s: unable to initialize job mutex.",
		 function );

		if( internal_job->owned_buffer != NULL )
		{
			memory_free(
			 internal_job->owned_buffer );
		}
		memory_free(
		 internal_job );

		return( -1 );
	}
	if( pthread_cond_init(
	     &( internal_job->condition ),
	     NULL ) != 0 )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_RUNTIME,
		 LIBCERROR_RUNTIME_ERROR_INITIALIZE_FAILED,
		 "%s: unable to initialize job condition.",
		 function );

		pthread_mutex_destroy(
		 &( internal_job->mutex ) );

		if( internal_job->owned_buffer != NULL )
		{
			memory_free(
			 internal_job->owned_buffer );
		}
		memory_free(
		 internal_job );

		return( -1 );
	}
#endif /* defined( HAVE_PTHREAD_H ) */
	scheduler->number_of_jobs++;
	scheduler->number_of_bytes += size;

	if( scheduler->number_of_worker_threads == 0 )
	{
		internal_job->calculation_result = libewf_checksum_calculate_adler32(
		                                    &( internal_job->checksum_value ),
		                                    internal_job->buffer,
		                                    internal_job->size,
		                                    internal_job->initial_value,
		                                    error );

		internal_job->completed = 1;

		if( internal_job->calculation_result != 1 )
		{
#if defined( HAVE_PTHREAD_H )
			pthread_cond_destroy(
			 &( internal_job->condition ) );
			pthread_mutex_destroy(
			 &( internal_job->mutex ) );
#endif
			if( internal_job->owned_buffer != NULL )
			{
				memory_free(
				 internal_job->owned_buffer );
			}
			memory_free(
			 internal_job );

			return( -1 );
		}
	}
	else
	{
#if defined( HAVE_PTHREAD_H )
		pthread_mutex_lock(
		 &( scheduler->queue_mutex ) );

		if( scheduler->queue_tail == NULL )
		{
			scheduler->queue_head = internal_job;
			scheduler->queue_tail = internal_job;
		}
		else
		{
			scheduler->queue_tail->next = internal_job;
			scheduler->queue_tail = internal_job;
		}
		pthread_cond_signal(
		 &( scheduler->queue_condition ) );

		pthread_mutex_unlock(
		 &( scheduler->queue_mutex ) );
#endif /* defined( HAVE_PTHREAD_H ) */
	}
	*job = internal_job;

	return( 1 );
}

int libewf_checksum_job_wait(
     libewf_checksum_job_t *job,
     uint32_t *checksum_value,
     libcerror_error_t **error )
{
	static char *function = "libewf_checksum_job_wait";

	if( job == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_ARGUMENTS,
		 LIBCERROR_ARGUMENT_ERROR_INVALID_VALUE,
		 "%s: invalid job.",
		 function );

		return( -1 );
	}
	if( checksum_value == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_ARGUMENTS,
		 LIBCERROR_ARGUMENT_ERROR_INVALID_VALUE,
		 "%s: invalid checksum value.",
		 function );

		return( -1 );
	}
#if defined( HAVE_PTHREAD_H )
	pthread_mutex_lock(
	 &( job->mutex ) );

	while( job->completed == 0 )
	{
		pthread_cond_wait(
		 &( job->condition ),
		 &( job->mutex ) );
	}
	pthread_mutex_unlock(
	 &( job->mutex ) );
#endif /* defined( HAVE_PTHREAD_H ) */
	if( job->calculation_result != 1 )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_RUNTIME,
		 LIBCERROR_RUNTIME_ERROR_GENERIC,
		 "%s: unable to calculate checksum.",
		 function );

		return( -1 );
	}
	*checksum_value = job->checksum_value;

	return( 1 );
}

int libewf_checksum_job_free(
     libewf_checksum_job_t **job,
     libcerror_error_t **error )
{
	static char *function = "libewf_checksum_job_free";

	if( job == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_ARGUMENTS,
		 LIBCERROR_ARGUMENT_ERROR_INVALID_VALUE,
		 "%s: invalid job.",
		 function );

		return( -1 );
	}
	if( *job == NULL )
	{
		return( 1 );
	}
#if defined( HAVE_PTHREAD_H )
	pthread_cond_destroy(
	 &( ( *job )->condition ) );
	pthread_mutex_destroy(
	 &( ( *job )->mutex ) );
#endif /* defined( HAVE_PTHREAD_H ) */
	if( ( *job )->owned_buffer != NULL )
	{
		memory_free(
		 ( *job )->owned_buffer );
	}
	memory_free(
	 *job );

	*job = NULL;

	return( 1 );
}

int libewf_checksum_scheduler_get_number_of_worker_threads(
     libewf_checksum_scheduler_t *scheduler,
     int *number_of_worker_threads,
     libcerror_error_t **error )
{
	static char *function = "libewf_checksum_scheduler_get_number_of_worker_threads";

	if( scheduler == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_ARGUMENTS,
		 LIBCERROR_ARGUMENT_ERROR_INVALID_VALUE,
		 "%s: invalid scheduler.",
		 function );

		return( -1 );
	}
	if( number_of_worker_threads == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_ARGUMENTS,
		 LIBCERROR_ARGUMENT_ERROR_INVALID_VALUE,
		 "%s: invalid number of worker threads.",
		 function );

		return( -1 );
	}
	*number_of_worker_threads = scheduler->number_of_worker_threads;

	return( 1 );
}

int libewf_checksum_scheduler_get_number_of_jobs(
     libewf_checksum_scheduler_t *scheduler,
     uint64_t *number_of_jobs,
     libcerror_error_t **error )
{
	static char *function = "libewf_checksum_scheduler_get_number_of_jobs";

	if( scheduler == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_ARGUMENTS,
		 LIBCERROR_ARGUMENT_ERROR_INVALID_VALUE,
		 "%s: invalid scheduler.",
		 function );

		return( -1 );
	}
	if( number_of_jobs == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_ARGUMENTS,
		 LIBCERROR_ARGUMENT_ERROR_INVALID_VALUE,
		 "%s: invalid number of jobs.",
		 function );

		return( -1 );
	}
	*number_of_jobs = scheduler->number_of_jobs;

	return( 1 );
}

int libewf_checksum_scheduler_get_number_of_bytes(
     libewf_checksum_scheduler_t *scheduler,
     uint64_t *number_of_bytes,
     libcerror_error_t **error )
{
	static char *function = "libewf_checksum_scheduler_get_number_of_bytes";

	if( scheduler == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_ARGUMENTS,
		 LIBCERROR_ARGUMENT_ERROR_INVALID_VALUE,
		 "%s: invalid scheduler.",
		 function );

		return( -1 );
	}
	if( number_of_bytes == NULL )
	{
		libcerror_error_set(
		 error,
		 LIBCERROR_ERROR_DOMAIN_ARGUMENTS,
		 LIBCERROR_ARGUMENT_ERROR_INVALID_VALUE,
		 "%s: invalid number of bytes.",
		 function );

		return( -1 );
	}
	*number_of_bytes = scheduler->number_of_bytes;

	return( 1 );
}
