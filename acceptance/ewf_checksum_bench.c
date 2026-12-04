/*
 * ewf_checksum_bench - throughput/correctness benchmark for the libewf
 * chunk checksum calculation modes (sync / parallel / deferred).
 *
 * Writes a deterministic data stream into a standard EWF image through the
 * public libewf handle API, optionally reopens the image read-only and
 * verifies every chunk checksum and every data byte. Prints one human
 * readable [bench] line and one BENCH_JSON line (also written to --json-out).
 *
 * This file is part of the uid66754 acceptance harness and is not part of
 * the installed libewf distribution.
 */

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <libewf.h>
#include <libcerror_error.h>

#define BENCH_SEED_U64 UINT64_C( 0x123456789abcdef0 )

typedef struct bench_options bench_options_t;

struct bench_options
{
	const char *image_base;
	size_t size_mib;
	size_t chunk_kib;
	int mode;
	int threads;
	int verify;
	const char *json_out;
};

static double bench_now_seconds( void )
{
	struct timespec timestamp;

	clock_gettime( CLOCK_MONOTONIC, &timestamp );

	return( (double) timestamp.tv_sec + (double) timestamp.tv_nsec / 1.0e9 );
}

/* xorshift64 deterministic pattern used for the reusable chunk block */
static uint64_t bench_xorshift64( uint64_t state )
{
	uint64_t x = state;

	x ^= x << 13;
	x ^= x >> 7;
	x ^= x << 17;

	return( x );
}

static void bench_build_pattern_block( uint8_t *block, size_t block_size )
{
	uint64_t state = BENCH_SEED_U64;
	size_t offset  = 0;
	uint64_t word  = 0;

	for( offset = 0; offset + sizeof( uint64_t ) <= block_size; offset += sizeof( uint64_t ) )
	{
		state = bench_xorshift64( state );
		word  = state;
		memcpy( &( block[ offset ] ), &word, sizeof( uint64_t ) );
	}
	if( offset < block_size )
	{
		memcpy( &( block[ offset ] ), &state, block_size - offset );
	}
}

/* Per-chunk marker in the first 8 bytes makes every chunk unique while the
 * bulk data is a fast memcpy of the shared pattern block.
 */
static uint64_t bench_chunk_marker( uint64_t chunk_index )
{
	return( BENCH_SEED_U64 ^ ( chunk_index * UINT64_C( 0x9e3779b97f4a7c15 ) ) );
}

static void bench_prepare_chunk_buffer(
     uint8_t *buffer,
     const uint8_t *pattern_block,
     size_t chunk_size,
     uint64_t chunk_index )
{
	uint64_t marker = bench_chunk_marker( chunk_index );

	memcpy(
	 buffer,
	 pattern_block,
	 chunk_size );

	memcpy(
	 buffer,
	 &marker,
	 sizeof( marker ) );
}

static int bench_parse_mode( const char *text, int *mode )
{
	if( text == NULL || mode == NULL )
	{
		return( -1 );
	}
	if( strcmp( text, "sync" ) == 0 )
	{
		*mode = LIBEWF_CHECKSUM_MODE_SYNC;
	}
	else if( strcmp( text, "parallel" ) == 0 )
	{
		*mode = LIBEWF_CHECKSUM_MODE_PARALLEL;
	}
	else if( strcmp( text, "deferred" ) == 0 )
	{
		*mode = LIBEWF_CHECKSUM_MODE_DEFERRED;
	}
	else
	{
		return( -1 );
	}
	return( 1 );
}

static const char *bench_mode_name( int mode )
{
	switch( mode )
	{
		case LIBEWF_CHECKSUM_MODE_SYNC:
			return( "sync" );
		case LIBEWF_CHECKSUM_MODE_PARALLEL:
			return( "parallel" );
		case LIBEWF_CHECKSUM_MODE_DEFERRED:
			return( "deferred" );
		default:
			return( "unknown" );
	}
}

static void bench_print_usage( FILE *stream, const char *program )
{
	fprintf(
	 stream,
	 "Usage: %s --image BASE --size-mib N --chunk-kib K --mode sync|parallel|deferred"
	 " --threads T [--verify] [--json-out PATH]\n",
	 program );
}

/* Reopens the image read-only and validates chunk checksums and data bytes */
static int bench_verify_image(
     const char *image_path,
     size_t size_mib,
     size_t chunk_kib,
     const uint8_t *pattern_block,
     uint64_t *checksum_errors_out,
     uint64_t *mismatches_out )
{
	libewf_handle_t *handle      = NULL;
	libcerror_error_t *error     = NULL;
	uint8_t *read_buffer         = NULL;
	uint8_t *expected_buffer     = NULL;
	char *filenames[ 1 ];
	size_t chunk_size            = chunk_kib * 1024;
	uint64_t number_of_chunks    = (uint64_t) size_mib * 1024ULL * 1024ULL / (uint64_t) chunk_size;
	uint64_t chunk_index         = 0;
	uint32_t checksum_errors32   = 0;
	uint64_t checksum_errors     = 0;
	uint64_t mismatches          = 0;
	ssize_t read_count           = 0;
	int result                   = 1;

	*checksum_errors_out = 0;
	*mismatches_out      = 0;

	filenames[ 0 ] = (char *) image_path;

	if( libewf_handle_initialize(
	     &handle,
	     (libewf_error_t **) &error ) != 1 )
	{
		fprintf( stderr, "verify: unable to initialize handle\n" );
		return( -1 );
	}
	if( libewf_handle_open(
	     handle,
	     filenames,
	     1,
	     LIBEWF_OPEN_READ,
	     (libewf_error_t **) &error ) != 1 )
	{
		fprintf( stderr, "verify: unable to open %s\n", image_path );
		libcerror_error_fprint( error, stderr );
		result = -1;
		goto cleanup;
	}
	read_buffer     = (uint8_t *) malloc( chunk_size );
	expected_buffer = (uint8_t *) malloc( chunk_size );

	if( read_buffer == NULL || expected_buffer == NULL )
	{
		fprintf( stderr, "verify: unable to allocate buffers\n" );
		result = -1;
		goto cleanup;
	}
	for( chunk_index = 0;
	     chunk_index < number_of_chunks;
	     chunk_index++ )
	{
		read_count = libewf_handle_read_buffer(
		              handle,
		              read_buffer,
		              chunk_size,
		              (libewf_error_t **) &error );

		if( read_count != (ssize_t) chunk_size )
		{
			fprintf(
			 stderr,
			 "verify: short read at chunk %" PRIu64 ": %zd\n",
			 chunk_index,
			 read_count );
			libcerror_error_fprint( error, stderr );
			result = -1;
			goto cleanup;
		}
		bench_prepare_chunk_buffer(
		 expected_buffer,
		 pattern_block,
		 chunk_size,
		 chunk_index );

		if( memcmp(
		     read_buffer,
		     expected_buffer,
		     chunk_size ) != 0 )
		{
			mismatches++;
			if( mismatches <= 4 )
			{
				fprintf(
				 stderr,
				 "verify: data mismatch at chunk %" PRIu64 "\n",
				 chunk_index );
			}
		}
	}
	if( libewf_handle_get_number_of_checksum_errors(
	     handle,
	     &checksum_errors32,
	     (libewf_error_t **) &error ) != 1 )
	{
		fprintf( stderr, "verify: unable to retrieve checksum errors\n" );
		libcerror_error_fprint( error, stderr );
		result = -1;
		goto cleanup;
	}
	checksum_errors = (uint64_t) checksum_errors32;

	if( checksum_errors != 0 || mismatches != 0 )
	{
		result = 0;
	}
	*checksum_errors_out = checksum_errors;
	*mismatches_out      = mismatches;

cleanup:
	if( handle != NULL )
	{
		libewf_handle_close(
		 handle,
		 (libewf_error_t **) &error );
		libewf_handle_free(
		 &handle,
		 NULL );
	}
	if( error != NULL )
	{
		libcerror_error_free(
		 &error );
	}
	free( read_buffer );
	free( expected_buffer );

	return( result );
}

int main( int argc, char *argv[] )
{
	bench_options_t options;
	libewf_handle_t *handle      = NULL;
	libcerror_error_t *error     = NULL;
	uint8_t *write_buffer        = NULL;
	uint8_t *pattern_block       = NULL;
	char *filenames[ 1 ];
	char image_path[ 2048 ];
	size_t chunk_size            = 0;
	uint64_t number_of_chunks    = 0;
	uint64_t chunk_index         = 0;
	uint64_t scheduler_chunks    = 0;
	uint64_t scheduler_bytes     = 0;
	int effective_threads        = 0;
	int nproc                    = (int) sysconf( _SC_NPROCESSORS_ONLN );
	double feed_start            = 0.0;
	double feed_end              = 0.0;
	double close_start           = 0.0;
	double close_end             = 0.0;
	double feed_seconds          = 0.0;
	double close_seconds         = 0.0;
	double total_seconds        = 0.0;
	double feed_mib_per_s       = 0.0;
	double mib_per_s             = 0.0;
	uint64_t verify_checksum_errors = 0;
	uint64_t verify_mismatches      = 0;
	int verify_result            = -1;
	int declaration              = 0;
	int argument_index           = 1;
	int rc                       = 1;
	FILE *json_file              = stdout;

	memset(
	 &options,
	 0,
	 sizeof( options ) );

	options.mode    = -1;
	options.threads = 0;

	while( argument_index < argc )
	{
		const char *argument = argv[ argument_index++ ];

		if( strcmp( argument, "--image" ) == 0 && argument_index < argc )
		{
			options.image_base = argv[ argument_index++ ];
		}
		else if( strcmp( argument, "--size-mib" ) == 0 && argument_index < argc )
		{
			options.size_mib = (size_t) strtoull( argv[ argument_index++ ], NULL, 10 );
		}
		else if( strcmp( argument, "--chunk-kib" ) == 0 && argument_index < argc )
		{
			options.chunk_kib = (size_t) strtoull( argv[ argument_index++ ], NULL, 10 );
		}
		else if( strcmp( argument, "--mode" ) == 0 && argument_index < argc )
		{
			if( bench_parse_mode( argv[ argument_index++ ], &( options.mode ) ) != 1 )
			{
				fprintf( stderr, "invalid --mode value\n" );
				bench_print_usage( stderr, argv[ 0 ] );
				return( 2 );
			}
		}
		else if( strcmp( argument, "--threads" ) == 0 && argument_index < argc )
		{
			options.threads = (int) strtol( argv[ argument_index++ ], NULL, 10 );
		}
		else if( strcmp( argument, "--verify" ) == 0 )
		{
			options.verify = 1;
		}
		else if( strcmp( argument, "--json-out" ) == 0 && argument_index < argc )
		{
			options.json_out = argv[ argument_index++ ];
		}
		else if( strcmp( argument, "--help" ) == 0 )
		{
			bench_print_usage( stdout, argv[ 0 ] );
			return( 0 );
		}
		else
		{
			fprintf( stderr, "unknown argument: %s\n", argument );
			bench_print_usage( stderr, argv[ 0 ] );
			return( 2 );
		}
	}
	if( options.image_base == NULL
	 || options.size_mib == 0
	 || options.chunk_kib == 0
	 || options.mode < 0 )
	{
		bench_print_usage( stderr, argv[ 0 ] );
		return( 2 );
	}
	/* Explicit declaration of the checksum policy. --mode is mandatory and
	 * there is no implicit default. The declaration code records whether
	 * deferred calculation was enabled (1) or the caller explicitly
	 * declared eager/non-deferred calculation (2).
	 */
	declaration = ( options.mode == LIBEWF_CHECKSUM_MODE_DEFERRED ) ? 1 : 2;

	chunk_size       = options.chunk_kib * 1024;
	number_of_chunks = (uint64_t) options.size_mib * 1024ULL * 1024ULL / (uint64_t) chunk_size;

	snprintf(
	 image_path,
	 sizeof( image_path ),
	 "%s.E01",
	 options.image_base );

	/* For write open libewf treats the filename as the segment base and
	 * appends the format extension (.E01) itself.
	 */
	filenames[ 0 ] = (char *) options.image_base;

	pattern_block = (uint8_t *) malloc( chunk_size );
	write_buffer  = (uint8_t *) malloc( chunk_size );

	if( pattern_block == NULL || write_buffer == NULL )
	{
		fprintf( stderr, "unable to allocate benchmark buffers\n" );
		goto done;
	}
	bench_build_pattern_block(
	 pattern_block,
	 chunk_size );

	if( options.json_out != NULL )
	{
		json_file = fopen( options.json_out, "w" );

		if( json_file == NULL )
		{
			fprintf( stderr, "unable to open JSON output: %s\n", options.json_out );
			goto done;
		}
	}
	if( libewf_handle_initialize(
	     &handle,
	     (libewf_error_t **) &error ) != 1 )
	{
		fprintf( stderr, "unable to initialize libewf handle\n" );
		libcerror_error_fprint( error, stderr );
		goto done;
	}
	if( libewf_handle_open(
	     handle,
	     filenames,
	     1,
	     LIBEWF_OPEN_WRITE,
	     (libewf_error_t **) &error ) != 1 )
	{
		fprintf( stderr, "unable to open %s for write\n", image_path );
		libcerror_error_fprint( error, stderr );
		goto done;
	}
	if( libewf_handle_set_format(
	     handle,
	     LIBEWF_FORMAT_ENCASE7,
	     (libewf_error_t **) &error ) != 1 )
	{
		fprintf( stderr, "unable to set format\n" );
		libcerror_error_fprint( error, stderr );
		goto done;
	}
	if( libewf_handle_set_compression_values(
	     handle,
	     LIBEWF_COMPRESSION_LEVEL_NONE,
	     0,
	     (libewf_error_t **) &error ) != 1 )
	{
		fprintf( stderr, "unable to set compression\n" );
		libcerror_error_fprint( error, stderr );
		goto done;
	}
	if( libewf_handle_set_bytes_per_sector(
	     handle,
	     512,
	     (libewf_error_t **) &error ) != 1 )
	{
		fprintf( stderr, "unable to set bytes per sector\n" );
		libcerror_error_fprint( error, stderr );
		goto done;
	}
	if( libewf_handle_set_sectors_per_chunk(
	     handle,
	     (uint32_t) ( chunk_size / 512 ),
	     (libewf_error_t **) &error ) != 1 )
	{
		fprintf( stderr, "unable to set sectors per chunk\n" );
		libcerror_error_fprint( error, stderr );
		goto done;
	}
	if( libewf_handle_set_media_size(
	     handle,
	     (size64_t) ( (uint64_t) options.size_mib * 1024ULL * 1024ULL ),
	     (libewf_error_t **) &error ) != 1 )
	{
		fprintf( stderr, "unable to set media size\n" );
		libcerror_error_fprint( error, stderr );
		goto done;
	}
	if( libewf_handle_set_checksum_mode(
	     handle,
	     options.mode,
	     options.threads,
	     (libewf_error_t **) &error ) != 1 )
	{
		fprintf( stderr, "unable to set checksum mode\n" );
		libcerror_error_fprint( error, stderr );
		goto done;
	}
	printf(
	 "[bench] image=%s size=%zu MiB chunk=%zu KiB mode=%s threads=%d nproc=%d declaration=%d\n",
	 image_path,
	 options.size_mib,
	 options.chunk_kib,
	 bench_mode_name( options.mode ),
	 options.threads,
	 nproc,
	 declaration );

	feed_start = bench_now_seconds();

	for( chunk_index = 0;
	     chunk_index < number_of_chunks;
	     chunk_index++ )
	{
		ssize_t write_count = 0;

		bench_prepare_chunk_buffer(
		 write_buffer,
		 pattern_block,
		 chunk_size,
		 chunk_index );

		write_count = libewf_handle_write_buffer(
		              handle,
		              write_buffer,
		              chunk_size,
		              (libewf_error_t **) &error );

		if( write_count != (ssize_t) chunk_size )
		{
			fprintf(
			 stderr,
			 "write failed at chunk %" PRIu64 ": %zd\n",
			 chunk_index,
			 write_count );
			libcerror_error_fprint( error, stderr );
			goto done;
		}
	}
	feed_end     = bench_now_seconds();
	feed_seconds = feed_end - feed_start;

	if( libewf_handle_get_checksum_statistics(
	     handle,
	     &scheduler_chunks,
	     &scheduler_bytes,
	     &effective_threads,
	     (libewf_error_t **) &error ) != 1 )
	{
		fprintf( stderr, "unable to retrieve checksum statistics\n" );
		libcerror_error_fprint( error, stderr );
		goto done;
	}
	close_start = bench_now_seconds();

	if( libewf_handle_close(
	     handle,
	     (libewf_error_t **) &error ) != 0 )
	{
		fprintf( stderr, "close failed\n" );
		libcerror_error_fprint( error, stderr );
		goto done;
	}
	close_end     = bench_now_seconds();
	close_seconds = close_end - close_start;
	total_seconds = feed_seconds + close_seconds;

	libewf_handle_free(
	 &handle,
	 NULL );
	handle = NULL;

	rc = 0;

	if( options.verify != 0 )
	{
		verify_result = bench_verify_image(
		                 image_path,
		                 options.size_mib,
		                 options.chunk_kib,
		                 pattern_block,
		                 &verify_checksum_errors,
		                 &verify_mismatches );

		if( verify_result != 1 )
		{
			fprintf(
			 stderr,
			 "verification failed (rc=%d): checksum_errors=%" PRIu64
			 " mismatches=%" PRIu64 "\n",
			 verify_result,
			 verify_checksum_errors,
			 verify_mismatches );
			rc = 1;
		}
	}
	feed_mib_per_s = (double) options.size_mib / feed_seconds;
	mib_per_s      = (double) options.size_mib / total_seconds;

	{
		char json_buffer[ 8192 ];
		int json_length = snprintf(
			json_buffer,
			sizeof( json_buffer ),
			"{\"ok\":%s,\"image\":\"%s\",\"size_mib\":%zu,"
			"\"chunk_kib\":%zu,\"mode\":\"%s\",\"threads\":%d,"
			"\"effective_threads\":%d,\"declaration\":%d,\"nproc\":%d,"
			"\"feed_seconds\":%.6f,\"close_seconds\":%.6f,"
			"\"total_seconds\":%.6f,\"feed_mib_per_s\":%.3f,\"mib_per_s\":%.3f,"
			"\"chunks_expected\":%" PRIu64 ",\"scheduler_chunks\":%" PRIu64 ","
			"\"scheduler_bytes\":%" PRIu64 ",\"verify\":\"%s\","
			"\"checksum_errors\":%" PRIu64 ",\"mismatches\":%" PRIu64 "}\n",
			rc == 0 ? "true" : "false",
			image_path,
			options.size_mib,
			options.chunk_kib,
			bench_mode_name( options.mode ),
			options.threads,
			effective_threads,
			declaration,
			nproc,
			feed_seconds,
			close_seconds,
			total_seconds,
			feed_mib_per_s,
			mib_per_s,
			number_of_chunks,
			scheduler_chunks,
			scheduler_bytes,
			options.verify != 0 ? ( verify_result == 1 ? "ok" : "failed" ) : "skipped",
			verify_checksum_errors,
			verify_mismatches );

		if( json_length > 0 )
		{
			fputs( json_buffer, json_file );
			if( json_file != stdout )
			{
				fclose( json_file );
				json_file = stdout;
			}
			printf( "BENCH_JSON=%s", json_buffer );
		}
	}
done:
	if( handle != NULL )
	{
		libewf_handle_close(
		 handle,
		 NULL );
		libewf_handle_free(
		 &handle,
		 NULL );
	}
	if( error != NULL )
	{
		libcerror_error_free(
		 &error );
	}
	free( write_buffer );
	free( pattern_block );

	return( rc );
}
