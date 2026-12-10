/***************************************************************************//**
**  \mainpage ZMat - A portable C-library and MATLAB/Octave toolbox for inline data compression
**
**  \author Qianqian Fang <q.fang at neu.edu>
**  \copyright Qianqian Fang, 2019-2020
**
**  ZMat provides an easy-to-use interface for stream compression and decompression.
**
**  It can be compiled as a MATLAB/Octave mex function (zipmat.mex/zmat.m) and compresses
**  arrays and strings in MATLAB/Octave. It can also be compiled as a lightweight
**  C-library (libzmat.a/libzmat.so) that can be called in C/C++/FORTRAN etc to
**  provide stream-level compression and decompression.
**
**  Currently, zmat/libzmat supports 6 different compression algorthms, including
**     - zlib and gzip : the most widely used algorithm algorithms for .zip and .gz files
**     - lzma and lzip : high compression ratio LZMA based algorithms for .lzma and .lzip files
**     - lz4 and lz4hc : real-time compression based on LZ4 and LZ4HC algorithms
**     - base64        : base64 encoding and decoding
**
**  Depencency: ZLib library: https://www.zlib.net/
**  author: (C) 1995-2017 Jean-loup Gailly and Mark Adler
**
**  Depencency: LZ4 library: https://lz4.github.io/lz4/
**  author: (C) 2011-2019, Yann Collet,
**
**  Depencency: Original LZMA library
**  author: Igor Pavlov
**
**  Depencency: Eazylzma: https://github.com/lloyd/easylzma
**  author: Lloyd Hilaiel (lloyd)
**
**  Depencency: base64_encode()/base64_decode()
**  \copyright 2005-2011, Jouni Malinen <j@w1.fi>
**
**  \section slicense License
**          GPL v3, see LICENSE.txt for details
*******************************************************************************/

/***************************************************************************//**
\file    zmatlib.c

@brief   Compression and decompression interfaces: zmat_run, zmat_encode, zmat_decode
*******************************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <assert.h>

#include "zmatlib.h"

#ifndef NO_PTHREAD
    #if defined(_MSC_VER)
        /* MSVC ships no pthreads, and the Windows wheels are built with it, so
         * map the handful of primitives used by the block-parallel codec onto
         * Win32 directly rather than disabling threading on that toolchain or
         * depending on blosc2's vendored shim being compiled in. */
        #include <windows.h>
typedef HANDLE zmat_thread_t;
typedef CRITICAL_SECTION zmat_mutex_t;
        #define zmat_mutex_init(m)    (InitializeCriticalSection(m), 0)
        #define zmat_mutex_lock(m)    EnterCriticalSection(m)
        #define zmat_mutex_unlock(m)  LeaveCriticalSection(m)
        #define zmat_mutex_destroy(m) DeleteCriticalSection(m)
        #define zmat_thread_join(t)   (WaitForSingleObject((t), INFINITE), CloseHandle(t))
    #else
        #include <pthread.h>
typedef pthread_t zmat_thread_t;
typedef pthread_mutex_t zmat_mutex_t;
        #define zmat_mutex_init(m)    pthread_mutex_init((m), NULL)
        #define zmat_mutex_lock(m)    pthread_mutex_lock(m)
        #define zmat_mutex_unlock(m)  pthread_mutex_unlock(m)
        #define zmat_mutex_destroy(m) pthread_mutex_destroy(m)
        #define zmat_thread_join(t)   pthread_join((t), NULL)
    #endif
#endif

#ifndef NO_ZLIB
    #include "zlib.h"
#else
    #include "miniz.h"
    #define GZIP_HEADER_SIZE 10
#endif

#ifndef NO_LZMA
    #include "easylzma/compress.h"
    #include "easylzma/decompress.h"
    #ifdef ZMAT_USE_LZMA_SDK
        #include "easylzma/lzma/XzEnc.h"
        #include "easylzma/lzma/Xz.h"
        #include "easylzma/lzma/Alloc.h"
        #ifndef _WIN32
            #include <pthread.h>
        #endif
    #endif
#endif

#ifndef NO_LZ4
    #include "lz4/lz4.h"
    #include "lz4/lz4hc.h"
#endif

#ifndef NO_BLOSC2
    #include "blosc2.h"
#endif

#ifndef NO_ZSTD
    #include "zstd.h"
    unsigned long long ZSTD_decompressBound(const void* src, size_t srcSize);
#endif

/**
 * @brief Maximum single allocation size (1 GB) to prevent runaway growth
 */
#define ZMAT_MAX_ALLOC  ((size_t)1 << 30)

/**
 * @brief Maximum number of realloc rounds during decompression
 */
#define ZMAT_MAX_DECOMPRESS_ROUNDS 20

/**
 * @brief Minimum decompression output buffer size
 */
#define ZMAT_MIN_OUTBUF 1024

/**
 * @brief Threads used for zlib/gzip when the caller does not ask for a count.
 *
 * Override at build time with -DZMAT_DEFAULT_NTHREAD=N. N=1 makes the threaded
 * path a no-op in practice; a negative nthread from the caller forces the
 * historical single-stream output, see zmat_run_indexed.
 */
#ifndef ZMAT_DEFAULT_NTHREAD
    #define ZMAT_DEFAULT_NTHREAD 8
#endif

#ifdef NO_ZLIB
int miniz_gzip_uncompress(void* in_data, size_t in_len,
                          void** out_data, size_t* out_len);
#endif

#ifndef NO_LZMA
/**
 * @brief Easylzma interface to perform compression
 *
 * @param[in] format: output format (0 for lzip format, 1 for lzma-alone format)
 * @param[in] inData: input stream buffer pointer
 * @param[in] inLen: input stream buffer length
 * @param[in] outData: output stream buffer pointer
 * @param[in] outLen: output stream buffer length
 * @param[in] level: positive number: use default compression level (5);
 *             negative interger: set compression level (-1, less, to -9, more compression)
 * @return return the fine grained lzma error code.
 */

int simpleCompress(elzma_file_format format,
                   const unsigned char* inData,
                   size_t inLen,
                   unsigned char** outData,
                   size_t* outLen,
                   int level,
                   int nthread);

/**
 * @brief Easylzma interface to perform decompression
 *
 * @param[in] format: output format (0 for lzip format, 1 for lzma-alone format)
 * @param[in] inData: input stream buffer pointer
 * @param[in] inLen: input stream buffer length
 * @param[in] outData: output stream buffer pointer
 * @param[in] outLen: output stream buffer length
 * @return return the fine grained lzma error code.
 */

int simpleDecompress(elzma_file_format format,
                     const unsigned char* inData,
                     size_t inLen,
                     unsigned char** outData,
                     size_t* outLen,
                     size_t* consumed);

#ifdef ZMAT_USE_LZMA_SDK
int xzCompress(const unsigned char* inData, size_t inLen,
               unsigned char** outData, size_t* outLen,
               int level, int nthread);
int xzDecompress(const unsigned char* inData, size_t inLen,
                 unsigned char** outData, size_t* outLen);
#ifndef _WIN32
int simpleCompressLzipMT(const unsigned char* inData, size_t inLen,
                         unsigned char** outData, size_t* outLen,
                         int level, int nthread);
#endif
#endif
#endif

/**
 * @brief Coarse grained error messages (encoder-specific detailed error codes are in the status parameter)
 *
 */

const char* zmat_errcode[] = {
    "No error", /*0*/
    "input can not be empty", /*-1*/
    "failed to initialize zlib", /*-2*/
    "zlib error, see info.status for error flag, often a result of mismatch in compression method", /*-3*/
    "easylzma error, see info.status for error flag, often a result of mismatch in compression method",/*-4*/
    "can not allocate output buffer",/*-5*/
    "lz4 error, see info.status for error flag, often a result of mismatch in compression method",/*-6*/
    "unsupported blosc2 codec",/*-7*/
    "blosc2 error, see info.status for error flag, often a result of mismatch in compression method",/*-8*/
    "zstd error, see info.status for error flag, often a result of mismatch in compression method",/*-9*/
    "miniz error, see info.status for error flag, often a result of mismatch in compression method",/*-10*/
    "unsupported method" /*-999*/
};

/**
 * @brief Convert error code to a string error message
 *
 * @param[in] id: zmat error code
 */

const char* zmat_error(int id) {
    if (id >= 0 && id < (int)(sizeof(zmat_errcode) / sizeof(zmat_errcode[0]))) {
        return zmat_errcode[id];
    } else {
        return "zmatlib: unknown error";
    }
}

/**
 * @brief Safely compute initial decompression buffer size (inputsize * multiplier),
 *        with overflow protection and floor/ceiling clamping.
 *
 * @param[in] inputsize: the compressed input size
 * @param[in] multiplier: initial growth multiplier (e.g. 4)
 * @return a safe allocation size
 */

static size_t zmat_initial_outbuf(size_t inputsize, size_t multiplier) {
    size_t outalloc = inputsize * multiplier;

    /* check for overflow */
    if (multiplier != 0 && outalloc / multiplier != inputsize) {
        outalloc = ZMAT_MAX_ALLOC;
    }

    if (outalloc < ZMAT_MIN_OUTBUF) {
        outalloc = ZMAT_MIN_OUTBUF;
    }

    if (outalloc > ZMAT_MAX_ALLOC) {
        outalloc = ZMAT_MAX_ALLOC;
    }

    return outalloc;
}

/**
 * @brief Safely grow a buffer by doubling, with overflow and cap checks.
 *
 * @param[in,out] buf: pointer to the buffer pointer (updated on success)
 * @param[in,out] alloc: pointer to current allocation size (updated on success)
 * @return 0 on success, -5 on failure (*buf is freed and set to NULL)
 */

static int zmat_grow_buf(unsigned char** buf, size_t* alloc) {
    size_t newalloc = (*alloc) * 2;

    /* overflow or exceeds cap */
    if (newalloc <= *alloc) {
        newalloc = (*alloc < ZMAT_MAX_ALLOC) ? ZMAT_MAX_ALLOC : 0;
    }

    if (newalloc > ZMAT_MAX_ALLOC) {
        newalloc = ZMAT_MAX_ALLOC;
    }

    /* if we can't actually grow, fail */
    if (newalloc <= *alloc) {
        free(*buf);
        *buf = NULL;
        return -5;
    }

    unsigned char* tmp = (unsigned char*)realloc(*buf, newalloc);

    if (tmp == NULL) {
        free(*buf);
        *buf = NULL;
        return -5;
    }

    *buf = tmp;
    *alloc = newalloc;
    return 0;
}

/**
 * @brief Shrink buffer to actual used size to free excess memory.
 *
 * @param[in,out] buf: pointer to the buffer pointer
 * @param[in] used: actual bytes used
 */

static void zmat_shrink_buf(unsigned char** buf, size_t used) {
    if (*buf != NULL && used > 0) {
        unsigned char* tmp = (unsigned char*)realloc(*buf, used);

        if (tmp != NULL) {
            *buf = tmp;
        }

        /* if shrink fails, the original pointer is still valid */
    }
}

/**
 * @brief Main interface to perform compression/decompression
 *
 * @param[in] inputsize: input stream buffer length
 * @param[in] inputstr: input stream buffer pointer
 * @param[in, out] outputsize: output stream buffer length
 * @param[in, out] outputbuf: output stream buffer pointer
 * @param[out] ret: encoder/decoder specific detailed error code (if error occurs)
 * @param[in] iscompress: 0: decompression, 1: use default compression level;
 *             negative interger: set compression level (-1, less, to -9, more compression)
 * @return return the coarse grained zmat error code; detailed error code is in ret.
 *
 * On error, *outputbuf is guaranteed to be NULL and *outputsize is 0.
 */

int zmat_run(const size_t inputsize, unsigned char* inputstr, size_t* outputsize, unsigned char** outputbuf, const int zipid, int* ret, const int iscompress) {
    z_stream zs;
    int clevel;
    union cflag {
        int iscompress;
        struct settings {
            char clevel;
            char nthread;
            char shuffle;
            char typesize;
        } param;
    } flags;

    *outputbuf = NULL;
    *outputsize = 0;

    flags.iscompress = iscompress;

    zs.zalloc = Z_NULL;
    zs.zfree = Z_NULL;
    zs.opaque = Z_NULL;

    if (inputsize == 0) {
        return -1;
    }

    clevel = flags.param.clevel;
    unsigned int nthread = (flags.param.nthread <= 0) ? 1 : (unsigned int)flags.param.nthread;
    (void)nthread;

    if (zipid == zmLabelac || zipid == zmSlabelac) {
        /**
          * labelac, slabelac: the input as one row of typesize-byte elements (when typesize divides it)
          */
        int es = flags.param.typesize;

        if (es != 1 && es != 2 && es != 4 && es != 8) {
            es = 1;
        }

        if (inputsize % (size_t)es) {
            es = 1;
        }

        if (zipid == zmSlabelac) {
            *ret = clevel ? zmat_slabelac_encode(inputstr, inputsize, es, inputsize / (size_t)es, 1, outputbuf, outputsize)
                   : zmat_slabelac_decode(inputstr, inputsize, outputbuf, outputsize);
        } else {
            *ret = clevel ? zmat_labelac_encode(inputstr, inputsize, es, inputsize / (size_t)es, 1, outputbuf, outputsize)
                   : zmat_labelac_decode(inputstr, inputsize, outputbuf, outputsize);
        }
        return *ret ? -4 : 0;
    }

    if (clevel) {
        /**
          * perform compression or encoding
          */
        if (zipid == zmBase64) {
            /**
              * base64 encoding
              */
            *outputbuf = base64_encode((const unsigned char*)inputstr, inputsize, outputsize, clevel);

            if (*outputbuf == NULL) {
                *outputsize = 0;
                return -5;
            }
        } else if (zipid == zmZlib || zipid == zmGzip) {
            /**
              * zlib (.zip) or gzip (.gz) compression
              */
            if (zipid == zmZlib) {
                if (deflateInit(&zs,  (clevel > 0) ? Z_DEFAULT_COMPRESSION : (-clevel)) != Z_OK) {
                    return -2;
                }
            } else {
#ifdef NO_ZLIB
                /* Initialize streaming buffer context (memset clears all fields) */
                memset(&zs, '\0', sizeof(zs));
                zs.next_in  = inputstr;
                zs.avail_in = inputsize;

                if (deflateInit2(&zs, (clevel > 0) ? Z_DEFAULT_COMPRESSION : (-clevel), Z_DEFLATED, -Z_DEFAULT_WINDOW_BITS, 9, Z_DEFAULT_STRATEGY) != Z_OK) {
                    return -2;
                }

#else

                if (deflateInit2(&zs, (clevel > 0) ? Z_DEFAULT_COMPRESSION : (-clevel), Z_DEFLATED, 15 | 16, MAX_MEM_LEVEL, Z_DEFAULT_STRATEGY) != Z_OK) {
                    return -2;
                }

#endif
            }

#ifdef NO_ZLIB

            if (zipid == zmGzip) {

                /*
                 * miniz based gzip compression code was adapted based on the following
                 * https://github.com/atheriel/fluent-bit/blob/8f0002b36601006240d50ea3c86769629d99b1e8/src/flb_gzip.c
                 */
                int flush = Z_NO_FLUSH;
                void* out_buf;
                size_t out_size;
                unsigned char* pb;
                const unsigned char gzip_magic_header [] = {0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 0xFF};

                /* use deflateBound for safe sizing, plus header + footer */
                out_size = deflateBound(&zs, inputsize) + GZIP_HEADER_SIZE + 8;

                out_buf = (unsigned char*)malloc(out_size);

                if (out_buf == NULL) {
                    deflateEnd(&zs);
                    return -5;
                }

                memcpy(out_buf, gzip_magic_header, GZIP_HEADER_SIZE);
                pb = (unsigned char*) out_buf + GZIP_HEADER_SIZE;

                while (1) {
                    zs.next_out  = pb + zs.total_out;
                    zs.avail_out = out_size - GZIP_HEADER_SIZE - 8 - zs.total_out;

                    if (zs.avail_in == 0) {
                        flush = Z_FINISH;
                    }

                    *ret = deflate(&zs, flush);

                    if (*ret == Z_STREAM_END) {
                        break;
                    } else if (*ret != Z_OK) {
                        deflateEnd(&zs);
                        free(out_buf);
                        return -3;
                    }
                }

                if (deflateEnd(&zs) != Z_OK) {
                    free(out_buf);
                    return -3;
                }

                *outputsize = zs.total_out;

                /* Construct the gzip checksum (CRC32 footer) */
                int footer_start = GZIP_HEADER_SIZE + *outputsize;
                pb = (unsigned char*) out_buf + footer_start;

                mz_ulong crc = mz_crc32(MZ_CRC32_INIT, inputstr, inputsize);
                *pb++ = crc & 0xFF;
                *pb++ = (crc >> 8) & 0xFF;
                *pb++ = (crc >> 16) & 0xFF;
                *pb++ = (crc >> 24) & 0xFF;
                *pb++ = inputsize & 0xFF;
                *pb++ = (inputsize >> 8) & 0xFF;
                *pb++ = (inputsize >> 16) & 0xFF;
                *pb++ = (inputsize >> 24) & 0xFF;

                /* update the final output buffer size */
                *outputsize += GZIP_HEADER_SIZE + 8;
                *outputbuf = (unsigned char*)out_buf;

                /* shrink to actual size */
                zmat_shrink_buf(outputbuf, *outputsize);
            } else {
#endif
                size_t bound = deflateBound(&zs, inputsize);
                *outputbuf = (unsigned char*)malloc(bound);

                if (*outputbuf == NULL) {
                    deflateEnd(&zs);
                    return -5;
                }

                zs.avail_in = inputsize;
                zs.next_in = (Bytef*)inputstr;
                zs.avail_out = bound;
                zs.next_out =  (Bytef*)(*outputbuf);

                *ret = deflate(&zs, Z_FINISH);
                *outputsize = zs.total_out;

                if (*ret != Z_STREAM_END && *ret != Z_OK) {
                    deflateEnd(&zs);
                    free(*outputbuf);
                    *outputbuf = NULL;
                    *outputsize = 0;
                    return -3;
                }

                deflateEnd(&zs);

                /* shrink to actual size */
                zmat_shrink_buf(outputbuf, *outputsize);
#ifdef NO_ZLIB
            }

#endif
#ifndef NO_LZMA
        } else if (zipid == zmLzma || zipid == zmLzip) {
            /**
              * lzma (.lzma) or lzip (.lzip) compression
              * for lzip with nthread>1: compress chunks in parallel (Option 3)
              */
#if defined(ZMAT_USE_LZMA_SDK) && !defined(_WIN32)
            if (zipid == zmLzip && nthread > 1) {
                *ret = simpleCompressLzipMT((unsigned char*)inputstr, inputsize,
                                            outputbuf, outputsize, clevel, nthread);
            } else
#endif
            {
                *ret = simpleCompress((elzma_file_format)(zipid - 3), (unsigned char*)inputstr,
                                      inputsize, outputbuf, outputsize, clevel, nthread);
            }

            if (*ret != ELZMA_E_OK) {
                if (*outputbuf) {
                    free(*outputbuf);
                    *outputbuf = NULL;
                }

                *outputsize = 0;
                return -4;
            }

#endif
#if defined(ZMAT_USE_LZMA_SDK) && !defined(NO_LZMA)
        } else if (zipid == zmXz) {
            /**
              * XZ (.xz) compression using LZMA2 with native multi-thread block encoding
              */
            *ret = xzCompress((unsigned char*)inputstr, inputsize, outputbuf, outputsize,
                              clevel, nthread);

            if (*ret != SZ_OK) {
                if (*outputbuf) {
                    free(*outputbuf);
                    *outputbuf = NULL;
                }

                *outputsize = 0;
                return -4;
            }

#endif
#ifndef NO_LZ4
        } else if (zipid == zmLz4 || zipid == zmLz4hc) {
            /**
              * lz4 or lz4hc compression
              */
            *outputsize = LZ4_compressBound(inputsize);

            if (*outputsize == 0) {
                return -6;
            }

            if (!(*outputbuf = (unsigned char*)malloc(*outputsize))) {
                *outputsize = 0;
                return -5;
            }

            if (zipid == zmLz4) {
                *outputsize = LZ4_compress_default((const char*)inputstr, (char*)(*outputbuf), inputsize, *outputsize);
            } else {
                *outputsize = LZ4_compress_HC((const char*)inputstr, (char*)(*outputbuf), inputsize, *outputsize, (clevel > 0) ? 8 : (-clevel));
            }

            *ret = *outputsize;

            if (*outputsize == 0) {
                free(*outputbuf);
                *outputbuf = NULL;
                return -6;
            }

            /* shrink to actual size */
            zmat_shrink_buf(outputbuf, *outputsize);

#endif
#ifndef NO_ZSTD
        } else if (zipid == zmZstd) {
            /**
              * zstd compression — uses MT worker threads when nthread > 1
              * (ZSTD_MULTITHREAD is compiled into the bundled zstd)
              */
            *outputsize = ZSTD_compressBound(inputsize);

            if (!(*outputbuf = (unsigned char*)malloc(*outputsize))) {
                *outputsize = 0;
                return -5;
            }

            {
                ZSTD_CCtx* zctx = ZSTD_createCCtx();

                if (!zctx) {
                    free(*outputbuf);
                    *outputbuf = NULL;
                    *outputsize = 0;
                    return -5;
                }

                ZSTD_CCtx_setParameter(zctx, ZSTD_c_compressionLevel,
                                       (clevel > 0) ? ZSTD_CLEVEL_DEFAULT : (-clevel));
                /* nbWorkers=0 → single-thread (no overhead); >=1 → MT worker threads */
                ZSTD_CCtx_setParameter(zctx, ZSTD_c_nbWorkers, (int)nthread > 1 ? (int)nthread : 0);

                *ret = (int)ZSTD_compress2(zctx, (char*)(*outputbuf), *outputsize,
                                           (const char*)inputstr, inputsize);
                ZSTD_freeCCtx(zctx);
            }

            if (ZSTD_isError((size_t)*ret)) {
                free(*outputbuf);
                *outputbuf = NULL;
                *outputsize = 0;
                return -9;
            }

            *outputsize = *ret;

            /* shrink to actual size */
            zmat_shrink_buf(outputbuf, *outputsize);

#endif
#ifndef NO_BLOSC2
        } else if (zipid >= zmBlosc2Blosclz && zipid <= zmBlosc2Zstd) {
            /**
              * blosc2 meta-compressor (support various filters and compression codecs)
              */
            unsigned int shuffle = 1, typesize = 4;
            const char* codecs[] = {"blosclz", "lz4", "lz4hc", "zlib", "zstd"};
            shuffle = (flags.param.shuffle == 0 || flags.param.shuffle == -1) ? 1 : flags.param.shuffle;
            typesize = (flags.param.typesize == 0 || flags.param.typesize == -1) ? 4 : flags.param.typesize;

            if (blosc1_set_compressor(codecs[zipid - zmBlosc2Blosclz]) == -1) {
                return -7;
            }

            blosc2_set_nthreads(nthread);

            *outputsize = inputsize + BLOSC2_MAX_OVERHEAD;

            if (!(*outputbuf = (unsigned char*)malloc(*outputsize))) {
                *outputsize = 0;
                return -5;
            }

            *ret = blosc1_compress((clevel > 0) ? 5 : (-clevel), shuffle, typesize, inputsize, (const void*)inputstr, (void*)(*outputbuf), *outputsize);

            if (*ret < 0) {
                free(*outputbuf);
                *outputbuf = NULL;
                *outputsize = 0;
                return -8;
            }

            *outputsize = *ret;

            /* shrink to actual size */
            zmat_shrink_buf(outputbuf, *outputsize);

#endif
        } else {
            return -999;
        }
    } else {
        /**
          * perform decompression or decoding
          */
        if (zipid == zmBase64) {
            /**
              * base64 decoding
              */
            *outputbuf = base64_decode((const unsigned char*)inputstr, inputsize, outputsize);

            if (*outputbuf == NULL) {
                *outputsize = 0;
                return -5;
            }
        } else if (zipid == zmZlib || zipid == zmGzip) {
            /**
              * zlib (.zip) or gzip (.gz) decompression
              */
            if (zipid == zmZlib) {
                if (inflateInit(&zs) != Z_OK) {
                    return -2;
                }
            } else {
#ifndef NO_ZLIB

                if (inflateInit2(&zs, 15 | 32) != Z_OK) {
                    return -2;
                }

#endif
            }

#ifdef NO_ZLIB

            if (zipid == zmZlib) {
#endif
                size_t outalloc = zmat_initial_outbuf(inputsize, 4);
                *outputbuf = (unsigned char*)malloc(outalloc);

                if (*outputbuf == NULL) {
                    inflateEnd(&zs);
                    return -5;
                }

                zs.avail_in = inputsize;
                zs.next_in = inputstr;
                zs.avail_out = outalloc;
                zs.next_out =  (Bytef*)(*outputbuf);

                int rounds = 0;

                while (1) {
                    *ret = inflate(&zs, Z_SYNC_FLUSH);

                    if (*ret == Z_STREAM_END) {
                        break;
                    }

                    if (*ret != Z_OK && *ret != Z_BUF_ERROR) {
                        inflateEnd(&zs);
                        free(*outputbuf);
                        *outputbuf = NULL;
                        return -3;
                    }

                    /* no progress with room left to write: the input ran out before
                       the stream ended (truncated data), and inflate would say so
                       forever; Z_OK with room left is progress (miniz returns it
                       after a block), so inflate is called again */
                    if (*ret == Z_BUF_ERROR && zs.avail_out != 0) {
                        inflateEnd(&zs);
                        free(*outputbuf);
                        *outputbuf = NULL;
                        return -3;
                    }

                    /* output buffer full — need to grow */
                    if (zs.avail_out == 0) {
                        rounds++;

                        if (rounds > ZMAT_MAX_DECOMPRESS_ROUNDS) {
                            inflateEnd(&zs);
                            free(*outputbuf);
                            *outputbuf = NULL;
                            return -5;
                        }

                        if (zmat_grow_buf(outputbuf, &outalloc) != 0) {
                            inflateEnd(&zs);
                            /* outputbuf already freed and set to NULL by zmat_grow_buf */
                            return -5;
                        }

                        zs.next_out = (Bytef*)(*outputbuf + zs.total_out);
                        zs.avail_out = outalloc - zs.total_out;
                    }
                }

                *outputsize = zs.total_out;

                if (*ret != Z_STREAM_END && *ret != Z_OK) {
                    inflateEnd(&zs);
                    free(*outputbuf);
                    *outputbuf = NULL;
                    *outputsize = 0;
                    return -3;
                }

                inflateEnd(&zs);

                /* shrink to actual size */
                zmat_shrink_buf(outputbuf, *outputsize);

#ifdef NO_ZLIB
            } else {

                *ret = miniz_gzip_uncompress(inputstr, inputsize, (void**)outputbuf, outputsize);

                if (*ret != 0) {
                    if (*outputbuf) {
                        free(*outputbuf);
                        *outputbuf = NULL;
                    }

                    *outputsize = 0;
                    return -10;
                }
            }

#endif

#ifndef NO_LZMA
        } else if (zipid == zmLzma || zipid == zmLzip) {
            /**
              * lzma (.lzma) or lzip (.lzip) decompression
              * lzip supports multi-member streams: loop over members
              */
            if (zipid == zmLzip) {
#if defined(ZMAT_USE_LZMA_SDK) && !defined(_WIN32)
                /* Attempt v1 backward-scan to locate multi-member boundaries.
                 * simpleCompressLzipMT() produces lzip v1 members: the version
                 * byte is 1 and an 8-byte member_size (little-endian uint64)
                 * is appended after the standard 12-byte footer.  Walking
                 * backward from the end of the stream using member_size gives
                 * exact per-member byte ranges.  Passing exact sizes to
                 * simpleDecompress avoids the consumed-overshoot bug where the
                 * decompressor reads ahead into subsequent members.
                 * The v0 decompressor ignores both the version byte and the
                 * trailing 8 bytes (it reads only the 12-byte footer).
                 */
                size_t n_members = 0;
                size_t* member_starts = NULL;
                size_t* member_sizes  = NULL;

                {
                    size_t end  = inputsize;
                    size_t cap  = 0;
                    int scan_ok = 1;

                    /* minimum v1 member: 6 header + some LZMA + 12 footer + 8 member_size */
                    while (end >= 40 && scan_ok) {
                        /* read 8-byte member_size as little-endian uint64 */
                        const unsigned char* ms_ptr = inputstr + end - 8;
                        unsigned long long ms64 = 0;
                        int k;

                        for (k = 0; k < 8; k++) {
                            ms64 |= ((unsigned long long)ms_ptr[k]) << (8 * k);
                        }

                        if (ms64 < 40 || ms64 > (unsigned long long)end) {
                            scan_ok = 0;
                            break;
                        }

                        size_t ms     = (size_t)ms64;
                        size_t mstart = end - ms;

                        /* verify lzip magic "LZIP" and version == 1 */
                        if (mstart + 5 > inputsize ||
                                inputstr[mstart]     != 'L' ||
                                inputstr[mstart + 1] != 'Z' ||
                                inputstr[mstart + 2] != 'I' ||
                                inputstr[mstart + 3] != 'P' ||
                                inputstr[mstart + 4] != 1) {
                            scan_ok = 0;
                            break;
                        }

                        /* grow member arrays if needed (appending in reverse order) */
                        if (n_members >= cap) {
                            size_t newcap = (cap == 0) ? 8 : cap * 2;
                            size_t* ts = (size_t*)realloc(member_starts, newcap * sizeof(size_t));
                            size_t* tz = (size_t*)realloc(member_sizes,  newcap * sizeof(size_t));

                            if (!ts || !tz) {
                                free(ts ? ts : member_starts);
                                free(tz ? tz : member_sizes);
                                member_starts = NULL;
                                member_sizes  = NULL;
                                n_members     = 0;
                                scan_ok       = 0;
                                break;
                            }

                            member_starts = ts;
                            member_sizes  = tz;
                            cap           = newcap;
                        }

                        member_starts[n_members] = mstart;  /* stored in reverse order */
                        member_sizes [n_members] = ms;
                        n_members++;
                        end = mstart;
                    }

                    /* scan succeeds when we consumed ALL input and found >= 2 members */
                    if (!scan_ok || end != 0 || n_members < 2) {
                        free(member_starts);
                        free(member_sizes);
                        member_starts = NULL;
                        member_sizes  = NULL;
                        n_members     = 0;
                    } else {
                        /* reverse arrays to restore forward order */
                        size_t lo = 0, hi = n_members - 1;

                        while (lo < hi) {
                            size_t ts = member_starts[lo];
                            member_starts[lo] = member_starts[hi];
                            member_starts[hi] = ts;
                            size_t tz = member_sizes[lo];
                            member_sizes[lo]  = member_sizes[hi];
                            member_sizes[hi]  = tz;
                            lo++;
                            hi--;
                        }
                    }
                }

                if (n_members >= 2) {
                    /* multi-member v1 path: decompress each member with exact byte range */
                    size_t total = 0;
                    unsigned char* accum = NULL;
                    size_t mi;
                    *ret = ELZMA_E_OK;

                    for (mi = 0; mi < n_members && *ret == ELZMA_E_OK; mi++) {
                        unsigned char* chunk = NULL;
                        size_t chunk_len = 0;
                        *ret = simpleDecompress(ELZMA_lzip,
                                                inputstr + member_starts[mi],
                                                member_sizes[mi],
                                                &chunk, &chunk_len, NULL);

                        if (*ret == ELZMA_E_OK) {
                            if (chunk_len > ZMAT_MAX_ALLOC - total) {
                                free(chunk);
                                free(accum);
                                free(member_starts);
                                free(member_sizes);
                                *outputsize = 0;
                                return -5;
                            }

                            unsigned char* tmp = (unsigned char*)realloc(accum, total + chunk_len);

                            if (!tmp) {
                                free(chunk);
                                free(accum);
                                free(member_starts);
                                free(member_sizes);
                                *outputsize = 0;
                                return -5;
                            }

                            accum = tmp;
                            memcpy(accum + total, chunk, chunk_len);
                            free(chunk);
                            total += chunk_len;
                        } else {
                            free(chunk);
                        }
                    }

                    free(member_starts);
                    free(member_sizes);
                    *outputbuf  = accum;
                    *outputsize = total;
                } else {
                    /* single-member or non-v1 stream: decompress directly */
                    *ret = simpleDecompress(ELZMA_lzip, (unsigned char*)inputstr,
                                            inputsize, outputbuf, outputsize, NULL);
                }

#else
                /* without ZMAT_USE_LZMA_SDK, always single-member */
                *ret = simpleDecompress(ELZMA_lzip, (unsigned char*)inputstr,
                                        inputsize, outputbuf, outputsize, NULL);
#endif
            } else {
                *ret = simpleDecompress(ELZMA_lzma, (unsigned char*)inputstr,
                                        inputsize, outputbuf, outputsize, NULL);
            }

            if (*ret != ELZMA_E_OK) {
                if (*outputbuf) {
                    free(*outputbuf);
                    *outputbuf = NULL;
                }

                *outputsize = 0;
                return -4;
            }

#endif
#if defined(ZMAT_USE_LZMA_SDK) && !defined(NO_LZMA)
        } else if (zipid == zmXz) {
            /**
              * XZ (.xz) decompression
              */
            *ret = xzDecompress((unsigned char*)inputstr, inputsize, outputbuf, outputsize);

            if (*ret != SZ_OK) {
                if (*outputbuf) {
                    free(*outputbuf);
                    *outputbuf = NULL;
                }

                *outputsize = 0;
                return -4;
            }

#endif
#ifndef NO_LZ4
        } else if (zipid == zmLz4 || zipid == zmLz4hc) {
            /**
              * lz4 or lz4hc decompression
              */
            size_t outalloc = zmat_initial_outbuf(inputsize, 4);
            int rounds = 0;

            if (!(*outputbuf = (unsigned char*)malloc(outalloc))) {
                return -5;
            }

            while ((*ret = LZ4_decompress_safe((const char*)inputstr, (char*)(*outputbuf), inputsize, outalloc)) < 0) {
                rounds++;

                if (rounds > ZMAT_MAX_DECOMPRESS_ROUNDS) {
                    free(*outputbuf);
                    *outputbuf = NULL;
                    *outputsize = 0;
                    return -6;
                }

                if (zmat_grow_buf(outputbuf, &outalloc) != 0) {
                    /* outputbuf already freed and set to NULL by zmat_grow_buf */
                    *outputsize = 0;
                    return -5;
                }
            }

            *outputsize = *ret;

            /* shrink to actual size */
            zmat_shrink_buf(outputbuf, *outputsize);

#endif
#ifndef NO_ZSTD
        } else if (zipid == zmZstd) {
            /**
              * zstd decompression
              */
            {
                unsigned long long zstd_bound = ZSTD_decompressBound(inputstr, inputsize);

                if (zstd_bound == ZSTD_CONTENTSIZE_ERROR || zstd_bound > ZMAT_MAX_ALLOC) {
                    *ret = -9;
                    *outputsize = 0;
                    return -9;
                }

                *outputsize = (size_t)zstd_bound;
            }

            if (!(*outputbuf = (unsigned char*)malloc(*outputsize))) {
                *ret = -5;
                *outputsize = 0;
                return -5;
            }

            *ret = ZSTD_decompress((void*)(*outputbuf), *outputsize, (const void*)inputstr, inputsize);

            if (ZSTD_isError(*ret)) {
                free(*outputbuf);
                *outputbuf = NULL;
                *outputsize = 0;
                return -9;
            }

            *outputsize = *ret;

            /* shrink to actual size */
            zmat_shrink_buf(outputbuf, *outputsize);

#endif
#ifndef NO_BLOSC2
        } else if (zipid >= zmBlosc2Blosclz && zipid <= zmBlosc2Zstd) {
            /**
              * blosc2 meta-compressor (support various filters and compression codecs)
              */
            size_t outalloc = zmat_initial_outbuf(inputsize, 4);
            int rounds = 0;

            if (!(*outputbuf = (unsigned char*)malloc(outalloc))) {
                return -5;
            }

            while ((*ret = blosc1_decompress((const char*)inputstr, (char*)(*outputbuf), outalloc)) <= 0) {
                rounds++;

                if (rounds > ZMAT_MAX_DECOMPRESS_ROUNDS) {
                    free(*outputbuf);
                    *outputbuf = NULL;
                    *outputsize = 0;
                    return -8;
                }

                if (zmat_grow_buf(outputbuf, &outalloc) != 0) {
                    /* outputbuf already freed and set to NULL by zmat_grow_buf */
                    *outputsize = 0;
                    return -5;
                }
            }

            *outputsize = *ret;

            /* shrink to actual size */
            zmat_shrink_buf(outputbuf, *outputsize);

#endif
        } else {
            return -999;
        }
    }

    return 0;
}

/*==============================================================================
 * Block-parallel zlib/gzip
 *
 * DEFLATE is a bit-oriented stream with no framing: a decoder cannot locate
 * block N without inflating everything before it, and back-references reach
 * arbitrarily far into the 32 KB window. Two things make a parallel codec
 * possible anyway:
 *
 *   - Z_FULL_FLUSH ends a block AND resets the window, so each block becomes
 *     independently inflatable while the concatenation stays an ordinary
 *     zlib/gzip stream that any decompressor can read start to finish.
 *   - the block offsets, free to record at compression time, are handed back
 *     to the caller so a later decode can go straight to block N.
 *
 * The block size is fixed rather than derived from the thread count, so the
 * output is a pure function of (data, level, blocksize) and stays byte-
 * identical however many threads produced it -- necessary when the compressed
 * bytes are content-addressed. Threads pull block indices from a shared
 * counter, so a block that compresses slowly cannot starve the others.
 *============================================================================*/

#ifndef NO_PTHREAD

/**
 * @brief Bytes of input per independently-deflated block.
 *
 * Matches jdata.zlibmt's default so the two implementations produce identical
 * streams. Larger blocks compress slightly better and parallelise less.
 */
#define ZMAT_BLOCKSIZE ((size_t)4 << 20)

#ifdef NO_ZLIB
    #define ZMAT_ADLER32(a, b, c) mz_adler32((a), (b), (c))
    #define ZMAT_CRC32(a, b, c)   mz_crc32((a), (b), (c))
    #define ZMAT_ADLER_INIT       MZ_ADLER32_INIT
    #define ZMAT_CRC_INIT         MZ_CRC32_INIT
#else
    #define ZMAT_ADLER32(a, b, c) adler32((a), (b), (c))
    #define ZMAT_CRC32(a, b, c)   crc32((a), (b), (c))
    #define ZMAT_ADLER_INIT       1
    #define ZMAT_CRC_INIT         0
#endif

/** @brief One unit of work: a slice of the input and where its output landed */
typedef struct {
    unsigned char* in;         /**< start of this block's input */
    size_t inlen;              /**< bytes of input in this block */
    unsigned char* out;        /**< malloc'ed compressed segment, or slice of the output */
    size_t outcap;             /**< capacity of out */
    size_t outlen;             /**< bytes actually produced */
    int status;                /**< zlib return code for this block */
} zmat_block;

/** @brief Shared state for the worker pool */
typedef struct zmat_pool_s {
    zmat_block* blocks;
    size_t nblock;
    size_t next;               /**< next block to claim; guarded by lock */
    zmat_mutex_t lock;
    int level;
    int failed;                /**< set by any worker that errors */
    void* (*fn)(void*);        /**< the worker, so the Win32 thunk can dispatch */
} zmat_pool;

#if defined(_MSC_VER)
/** @brief Win32 entry point: adapts the pthread-shaped worker signature */
static DWORD WINAPI zmat_thread_thunk(LPVOID arg) {
    zmat_pool* pool = (zmat_pool*)arg;
    pool->fn(pool);
    return 0;
}
#endif

/** @brief Claim the next unprocessed block, or return 0 when none are left */
static int zmat_pool_next(zmat_pool* pool, size_t* idx) {
    int havework = 0;
    zmat_mutex_lock(&pool->lock);

    if (pool->next < pool->nblock && !pool->failed) {
        *idx = pool->next++;
        havework = 1;
    }

    zmat_mutex_unlock(&pool->lock);
    return havework;
}

/** @brief Mark the whole job failed so the other workers stop early */
static void zmat_pool_fail(zmat_pool* pool) {
    zmat_mutex_lock(&pool->lock);
    pool->failed = 1;
    zmat_mutex_unlock(&pool->lock);
}

/**
 * @brief Deflate one block into a self-contained FULL_FLUSH-terminated segment
 */
static void* zmat_deflate_worker(void* arg) {
    zmat_pool* pool = (zmat_pool*)arg;
    size_t idx;

    while (zmat_pool_next(pool, &idx)) {
        zmat_block* blk = &pool->blocks[idx];
        z_stream zs;
        memset(&zs, 0, sizeof(zs));

        /* raw deflate: this block carries no zlib/gzip wrapper of its own */
        /* memLevel 8 is zlib's default; MAX_MEM_LEVEL would compress slightly
         * better but would no longer match a serial deflate or jdata.zlibmt */
        if (deflateInit2(&zs, pool->level, Z_DEFLATED, -MAX_WBITS,
                         8, Z_DEFAULT_STRATEGY) != Z_OK) {
            blk->status = -2;
            zmat_pool_fail(pool);
            return NULL;
        }

        zs.next_in = (Bytef*)blk->in;
        zs.avail_in = (uInt)blk->inlen;
        zs.next_out = (Bytef*)blk->out;
        zs.avail_out = (uInt)blk->outcap;

        /* FULL_FLUSH, not FINISH: FINISH would set BFINAL and stop every
         * decoder at the end of this block */
        blk->status = deflate(&zs, Z_FULL_FLUSH);

        if (blk->status != Z_OK || zs.avail_in != 0) {
            deflateEnd(&zs);
            zmat_pool_fail(pool);
            return NULL;
        }

        blk->outlen = pool->blocks[idx].outcap - zs.avail_out;
        deflateEnd(&zs);
    }

    return NULL;
}

/**
 * @brief Inflate one block from its recorded offset into its output slice
 */
static void* zmat_inflate_worker(void* arg) {
    zmat_pool* pool = (zmat_pool*)arg;
    size_t idx;

    while (zmat_pool_next(pool, &idx)) {
        zmat_block* blk = &pool->blocks[idx];
        z_stream zs;
        memset(&zs, 0, sizeof(zs));

        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
            blk->status = -2;
            zmat_pool_fail(pool);
            return NULL;
        }

        zs.next_in = (Bytef*)blk->in;
        zs.avail_in = (uInt)blk->inlen;
        zs.next_out = (Bytef*)blk->out;
        zs.avail_out = (uInt)blk->outcap;

        blk->status = inflate(&zs, Z_SYNC_FLUSH);
        blk->outlen = blk->outcap - zs.avail_out;
        inflateEnd(&zs);

        /* the index must describe the stream exactly; a short block means it
         * does not, and guessing would hand back wrong bytes */
        if (blk->outlen != blk->outcap) {
            zmat_pool_fail(pool);
            return NULL;
        }
    }

    return NULL;
}

/** @brief Run a worker pool over the blocks, joining all threads before return */
static int zmat_pool_run(zmat_pool* pool, void* (*fn)(void*), int nthread) {
    zmat_thread_t* tid;
    int i, spawned = 0;
    size_t want = (size_t)nthread;

    if (want > pool->nblock) {
        want = pool->nblock;
    }

    if (want < 1) {
        want = 1;
    }

    if (zmat_mutex_init(&pool->lock) != 0) {
        return -5;
    }

    pool->fn = fn;
    tid = (zmat_thread_t*)calloc(want, sizeof(zmat_thread_t));

    if (!tid) {
        zmat_mutex_destroy(&pool->lock);
        return -5;
    }

    for (i = 0; i < (int)want; i++) {
#if defined(_MSC_VER)
        tid[i] = CreateThread(NULL, 0, zmat_thread_thunk, pool, 0, NULL);

        if (tid[i] == NULL) {
            break;
        }

#else

        if (pthread_create(&tid[i], NULL, fn, pool) != 0) {
            break;
        }

#endif
        spawned++;
    }

    if (spawned == 0) {
        /* no threads available: do the work on this thread so the call still
         * succeeds, just serially */
        fn(pool);
    }

    for (i = 0; i < spawned; i++) {
        zmat_thread_join(tid[i]);
    }

    free(tid);
    zmat_mutex_destroy(&pool->lock);
    return pool->failed ? -3 : 0;
}

/**
 * @brief Compress a buffer to a standard zlib or gzip stream using threads
 *
 * @param[in] inputsize: input length
 * @param[in] inputstr: input buffer
 * @param[out] outputsize: length of the compressed stream
 * @param[out] outputbuf: malloc'ed compressed stream, caller frees
 * @param[in] is_gzip: 0 for a zlib wrapper, 1 for a gzip wrapper
 * @param[in] nthread: worker threads, capped by the block count
 * @param[in] level: zlib compression level 0-9
 * @param[out] offsets: malloc'ed flat index, 2*(nblock+1) entries laid out as
 *             compressed0, uncompressed0, compressed1, ... with a final
 *             sentinel row closing the last block; NULL if not wanted
 * @param[out] noffsets: number of size_t entries written to offsets
 * @param[out] ret: zlib status of the last block
 * @return 0 on success, negative zmat error code otherwise
 */
static int zmat_deflate_blocks(const size_t inputsize, unsigned char* inputstr,
                               size_t* outputsize, unsigned char** outputbuf,
                               int is_gzip, int nthread, int level,
                               size_t** offsets, size_t* noffsets, int* ret) {
    static const unsigned char gzhdr[10] = {0x1F, 0x8B, 8, 0, 0, 0, 0, 0, 0, 0xFF};
    zmat_pool pool;
    size_t nblock, i, pos, uncomp, hdrlen, total;
    unsigned char* out = NULL;
    size_t* idx = NULL;
    z_stream tail;
    unsigned char tailbuf[64];
    size_t taillen = 0;
    int rc;

    memset(&pool, 0, sizeof(pool));
    nblock = (inputsize + ZMAT_BLOCKSIZE - 1) / ZMAT_BLOCKSIZE;

    if (nblock == 0) {
        nblock = 1;
    }

    pool.blocks = (zmat_block*)calloc(nblock, sizeof(zmat_block));

    if (!pool.blocks) {
        return -5;
    }

    /* Every block gets its own bound-sized output buffer. Blocks are equal
     * sized apart from the remainder, which is what pigz does and what the
     * earlier attempt in this repo got wrong -- it capped the block count at
     * the thread count while keeping a fixed block size, so the final block
     * received almost the whole input and no speedup was possible. */
    for (i = 0; i < nblock; i++) {
        size_t start = i * ZMAT_BLOCKSIZE;
        size_t len = inputsize - start;

        if (len > ZMAT_BLOCKSIZE) {
            len = ZMAT_BLOCKSIZE;
        }

        pool.blocks[i].in = inputstr + start;
        pool.blocks[i].inlen = len;
        /* compressBound is a safe per-block bound; +64 covers the flush marker */
        pool.blocks[i].outcap = compressBound((uLong)len) + 64;
        pool.blocks[i].out = (unsigned char*)malloc(pool.blocks[i].outcap);

        if (!pool.blocks[i].out) {
            for (pos = 0; pos < i; pos++) {
                free(pool.blocks[pos].out);
            }

            free(pool.blocks);
            return -5;
        }
    }

    pool.nblock = nblock;
    pool.level = (level > 0) ? Z_DEFAULT_COMPRESSION : (-level);
    rc = zmat_pool_run(&pool, zmat_deflate_worker, nthread);
    *ret = pool.blocks[nblock - 1].status;

    if (rc != 0) {
        for (i = 0; i < nblock; i++) {
            free(pool.blocks[i].out);
        }

        free(pool.blocks);
        return rc;
    }

    /* the terminating empty final block, produced the same way a serial
     * deflate would end the stream */
    memset(&tail, 0, sizeof(tail));

    if (deflateInit2(&tail, pool.level, Z_DEFLATED, -MAX_WBITS,
                     8, Z_DEFAULT_STRATEGY) == Z_OK) {
        tail.next_out = (Bytef*)tailbuf;
        tail.avail_out = (uInt)sizeof(tailbuf);
        deflate(&tail, Z_FINISH);
        taillen = sizeof(tailbuf) - tail.avail_out;
        deflateEnd(&tail);
    }

    hdrlen = is_gzip ? sizeof(gzhdr) : 2;
    total = hdrlen + taillen + (is_gzip ? 8 : 4);

    for (i = 0; i < nblock; i++) {
        total += pool.blocks[i].outlen;
    }

    out = (unsigned char*)malloc(total);
    idx = (size_t*)malloc(2 * (nblock + 1) * sizeof(size_t));

    if (!out || !idx) {
        free(out);
        free(idx);

        for (i = 0; i < nblock; i++) {
            free(pool.blocks[i].out);
        }

        free(pool.blocks);
        return -5;
    }

    if (is_gzip) {
        memcpy(out, gzhdr, sizeof(gzhdr));
    } else {
        /* CMF/FLG for a 32 KB window at this level, with the check bits set so
         * (CMF<<8|FLG) is a multiple of 31 */
        unsigned int cmf = 0x78, flg;
        /* resolve Z_DEFAULT_COMPRESSION before deriving FLEVEL, or level-6 data
         * ends up advertising level 0 in its header */
        int actual = (pool.level == Z_DEFAULT_COMPRESSION) ? 6 : pool.level;
        unsigned int flevel = (actual <= 1) ? 0 : (actual <= 5 ? 1 : (actual == 6 ? 2 : 3));
        flg = flevel << 6;
        flg += 31 - ((cmf << 8 | flg) % 31);
        out[0] = (unsigned char)cmf;
        out[1] = (unsigned char)flg;
    }

    pos = hdrlen;
    uncomp = 0;

    for (i = 0; i < nblock; i++) {
        idx[2 * i] = pos;
        idx[2 * i + 1] = uncomp;
        memcpy(out + pos, pool.blocks[i].out, pool.blocks[i].outlen);
        pos += pool.blocks[i].outlen;
        uncomp += pool.blocks[i].inlen;
        free(pool.blocks[i].out);
    }

    idx[2 * nblock] = pos;         /* sentinel closes the last block */
    idx[2 * nblock + 1] = uncomp;
    free(pool.blocks);

    memcpy(out + pos, tailbuf, taillen);
    pos += taillen;

    if (is_gzip) {
        unsigned long crc = ZMAT_CRC32(ZMAT_CRC_INIT, inputstr, (unsigned int)inputsize);
        out[pos++] = (unsigned char)(crc & 0xFF);
        out[pos++] = (unsigned char)((crc >> 8) & 0xFF);
        out[pos++] = (unsigned char)((crc >> 16) & 0xFF);
        out[pos++] = (unsigned char)((crc >> 24) & 0xFF);
        out[pos++] = (unsigned char)(inputsize & 0xFF);
        out[pos++] = (unsigned char)((inputsize >> 8) & 0xFF);
        out[pos++] = (unsigned char)((inputsize >> 16) & 0xFF);
        out[pos++] = (unsigned char)((inputsize >> 24) & 0xFF);
    } else {
        unsigned long ad = ZMAT_ADLER32(ZMAT_ADLER_INIT, inputstr, (unsigned int)inputsize);
        out[pos++] = (unsigned char)((ad >> 24) & 0xFF);
        out[pos++] = (unsigned char)((ad >> 16) & 0xFF);
        out[pos++] = (unsigned char)((ad >> 8) & 0xFF);
        out[pos++] = (unsigned char)(ad & 0xFF);
    }

    *outputbuf = out;
    *outputsize = pos;

    if (offsets && noffsets) {
        *offsets = idx;
        *noffsets = 2 * (nblock + 1);
    } else {
        free(idx);
    }

    return 0;
}

/**
 * @brief Decompress a block-indexed stream using threads
 *
 * @param[in] offsets: the index produced by zmat_deflate_blocks
 * @param[in] noffsets: number of entries in offsets
 * @return 0 on success; -3 if the index does not describe the stream, in which
 *         case the caller should fall back to a serial inflate
 */
static int zmat_inflate_blocks(const size_t inputsize, unsigned char* inputstr,
                               size_t* outputsize, unsigned char** outputbuf,
                               int nthread, const size_t* offsets, size_t noffsets,
                               int* ret) {
    zmat_pool pool;
    size_t nblock, i, outlen;
    unsigned char* out;
    int rc;

    if (!offsets || noffsets < 4 || (noffsets & 1)) {
        return -3;
    }

    nblock = noffsets / 2 - 1;
    outlen = offsets[2 * nblock + 1];

    /* sanity: the index must stay inside the buffers it describes, and the
     * first block must start the output -- otherwise its leading bytes would
     * be returned uninitialized */
    if (offsets[1] != 0 || offsets[2 * nblock] > inputsize || outlen == 0 || outlen > ZMAT_MAX_ALLOC) {
        return -3;
    }

    for (i = 0; i < nblock; i++) {
        if (offsets[2 * i] >= offsets[2 * i + 2] || offsets[2 * i + 1] >= offsets[2 * i + 3]) {
            return -3;
        }
    }

    memset(&pool, 0, sizeof(pool));
    pool.blocks = (zmat_block*)calloc(nblock, sizeof(zmat_block));

    if (!pool.blocks) {
        return -5;
    }

    out = (unsigned char*)malloc(outlen);

    if (!out) {
        free(pool.blocks);
        return -5;
    }

    /* every block writes into a disjoint slice of one allocation, so the
     * workers never touch the same bytes and no locking is needed */
    for (i = 0; i < nblock; i++) {
        pool.blocks[i].in = inputstr + offsets[2 * i];
        pool.blocks[i].inlen = offsets[2 * i + 2] - offsets[2 * i];
        pool.blocks[i].out = out + offsets[2 * i + 1];
        pool.blocks[i].outcap = offsets[2 * i + 3] - offsets[2 * i + 1];
    }

    pool.nblock = nblock;
    rc = zmat_pool_run(&pool, zmat_inflate_worker, nthread);
    *ret = pool.blocks[nblock - 1].status;
    free(pool.blocks);

    if (rc != 0) {
        free(out);
        return -3;
    }

    *outputbuf = out;
    *outputsize = outlen;
    return 0;
}

#endif /* NO_PTHREAD */

/**
 * @brief Compression/decompression with an optional block index
 *
 * Behaves exactly like zmat_run except that zlib and gzip gain a threaded
 * path. On compression, when nthread > 1, the input is deflated in fixed-size
 * blocks concurrently and, if offsets is non-NULL, the block index is returned
 * alongside. On decompression, when an index is supplied and nthread > 1, the
 * blocks are inflated concurrently; if the index does not describe the stream
 * the call falls back to the ordinary serial path rather than failing, since
 * the payload is a valid stream either way.
 *
 * Every other codec, and zlib/gzip with a single thread, is handed straight to
 * zmat_run, so the bytes are unchanged.
 *
 * @param[out] offsets: on compression, malloc'ed index (caller frees) or NULL;
 *             on decompression, an index previously produced here, or NULL
 * @param[in,out] noffsets: entry count for offsets
 */
int zmat_run_indexed(const size_t inputsize, unsigned char* inputstr, size_t* outputsize,
                     unsigned char** outputbuf, const int zipid, int* ret, const int iscompress,
                     size_t** offsets, size_t* noffsets) {
    union cflag {
        int iscompress;
        struct settings {
            char clevel;
            char nthread;
            char shuffle;
            char typesize;
        } param;
    } flags;
    int nthread, reqthread;

    flags.iscompress = iscompress;
    /* nthread == 0 means the caller never asked about threading; 1 or more is
     * an explicit request. The distinction matters: the blocked construction
     * changes the compressed bytes, so it must be opt-in, and it must then be
     * used for every explicit thread count including 1. Gating on nthread > 1
     * instead would make nthread=1 and nthread=2 disagree byte for byte, which
     * breaks content addressing of the compressed payload; gating on anything
     * always-true would change the output of existing callers. */
    reqthread = (int)flags.param.nthread;

    if (reqthread == 0) {
        /* caller said nothing: use the build-time default */
        reqthread = ZMAT_DEFAULT_NTHREAD;
    }

    /* A negative count is an explicit request for the historical single-stream
     * output. It is the only way back to those exact bytes now that the
     * threaded path is the default, and it is needed to reproduce data written
     * by earlier releases. */
    nthread = (reqthread <= 0) ? 1 : reqthread;

#ifndef NO_PTHREAD

    if ((zipid == zmZlib || zipid == zmGzip) && reqthread >= 1 &&
            inputsize > ZMAT_BLOCKSIZE) {
        if (flags.param.clevel) {
            int rc;
            *outputbuf = NULL;
            *outputsize = 0;
            rc = zmat_deflate_blocks(inputsize, inputstr, outputsize, outputbuf,
                                     (zipid == zmGzip), nthread, flags.param.clevel,
                                     offsets, noffsets, ret);

            if (rc == 0) {
                return 0;
            }

            /* threaded deflate failed; the serial path still works */
        } else if (offsets && noffsets && *offsets && *noffsets >= 4) {
            /* an index is only a speed hint; it is verified in
             * zmat_inflate_blocks and discarded if it does not fit */
            int rc;
            unsigned char* buf = NULL;
            size_t len = 0;
            rc = zmat_inflate_blocks(inputsize, inputstr, &len, &buf, nthread,
                                     *offsets, *noffsets, ret);

            if (rc == 0) {
                *outputbuf = buf;
                *outputsize = len;
                return 0;
            }

            /* index unusable -- fall through to the serial inflate below */
        }
    }

#else
    (void)nthread;
    (void)reqthread;
#endif

    if (offsets && noffsets && flags.param.clevel) {
        *offsets = NULL;
        *noffsets = 0;
    }

    return zmat_run(inputsize, inputstr, outputsize, outputbuf, zipid, ret, iscompress);
}

/**
 * @brief Simplified interface to perform compression (use default compression level)
 *
 * @param[in] inputsize: input stream buffer length
 * @param[in] inputstr: input stream buffer pointer
 * @param[in] outputsize: output stream buffer length
 * @param[in] outputbuf: output stream buffer pointer
 * @param[in] ret: encoder/decoder specific detailed error code (if error occurs)
 * @return return the coarse grained zmat error code; detailed error code is in ret.
 */

int zmat_encode(const size_t inputsize, unsigned char* inputstr, size_t* outputsize, unsigned char** outputbuf, const int zipid, int* ret) {
    /* Routed through the indexed entry point with a null index so that zlib and
     * gzip pick up ZMAT_DEFAULT_NTHREAD. This is the path the Fortran binding
     * and plain C callers take, and it is otherwise identical to zmat_run. */
    size_t* offsets = NULL;
    size_t noffsets = 0;
    return zmat_run_indexed(inputsize, inputstr, outputsize, outputbuf, zipid, ret, 1,
                            &offsets, &noffsets);
}

/**
 * @brief Simplified interface to perform decompression
 *
 * @param[in] inputsize: input stream buffer length
 * @param[in] inputstr: input stream buffer pointer
 * @param[in] outputsize: output stream buffer length
 * @param[in] outputbuf: output stream buffer pointer
 * @param[in] ret: encoder/decoder specific detailed error code (if error occurs)
 * @return return the coarse grained zmat error code; detailed error code is in ret.
 */

int zmat_decode(const size_t inputsize, unsigned char* inputstr, size_t* outputsize, unsigned char** outputbuf, const int zipid, int* ret) {
    size_t* offsets = NULL;
    size_t noffsets = 0;
    return zmat_run_indexed(inputsize, inputstr, outputsize, outputbuf, zipid, ret, 0,
                            &offsets, &noffsets);
}

/**
 * @brief Look up a string in a string list and return the index
 *
 * @param[in] origkey: string to be looked up
 * @param[out] table: the dictionary where the string is searched
 * @return if found, return the index of the string in the dictionary, otherwise -1.
 */

int zmat_keylookup(char* origkey, const char* table[]) {
    int i = 0;
    char* key = (char*)malloc(strlen(origkey) + 1);

    if (key == NULL) {
        return -1;
    }

    memcpy(key, origkey, strlen(origkey) + 1);

    while (key[i]) {
        key[i] = tolower(key[i]);
        i++;
    }

    i = 0;

    while (table[i] && table[i][0] != '\0') {
        if (strcmp(key, table[i]) == 0) {
            free(key);
            return i;
        }

        i++;
    }

    free(key);
    return -1;
}

/**
 * @brief Free the output buffer to facilitate use in fortran
 *
 * @param[in,out] outputbuf: the outputbuf buffer's initial address to be freed
 */

void zmat_free(unsigned char** outputbuf) {
    if (*outputbuf) {
        free(*outputbuf);
    }

    *outputbuf = NULL;
}

/*
 * @brief Base64 encoding/decoding (RFC1341)
 * @author Copyright (c) 2005-2011, Jouni Malinen <j@w1.fi>
 *
 * This software may be distributed under the terms of the BSD license.
 * See README for more details.
 */

static const unsigned char base64_table[65] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/**
 * @brief base64_encode - Base64 encode
 * @src: Data to be encoded
 * @len: Length of the data to be encoded
 * @out_len: Pointer to output length variable, or %NULL if not used
 * Returns: Allocated buffer of out_len bytes of encoded data,
 * or %NULL on failure
 *
 * Caller is responsible for freeing the returned buffer. Returned buffer is
 * nul terminated to make it easier to use as a C string. The nul terminator is
 * not included in out_len.
 */

unsigned char* base64_encode(const unsigned char* src, size_t len,
                             size_t* out_len, int mode) {
    unsigned char* out, *pos;
    const unsigned char* end, *in;
    size_t olen;
    size_t line_len;

    olen = len * 4 / 3 + 4; /* 3-byte blocks to 4-byte */

    if (olen < len) {
        return NULL;    /* integer overflow */
    }

    olen += olen / 72; /* line feeds */
    olen++; /* nul termination */

    if (olen < len) {
        return NULL;    /* integer overflow */
    }

    out = (unsigned char*)malloc(olen);

    if (out == NULL) {
        return NULL;
    }

    end = src + len;
    in = src;
    pos = out;
    line_len = 0;

    while (end - in >= 3) {
        *pos++ = base64_table[in[0] >> 2];
        *pos++ = base64_table[((in[0] & 0x03) << 4) | (in[1] >> 4)];
        *pos++ = base64_table[((in[1] & 0x0f) << 2) | (in[2] >> 6)];
        *pos++ = base64_table[in[2] & 0x3f];
        in += 3;
        line_len += 4;

        if (mode > 1 && line_len >= 72) {
            *pos++ = '\n';
            line_len = 0;
        }
    }

    if (end - in) {
        *pos++ = base64_table[in[0] >> 2];

        if (end - in == 1) {
            *pos++ = base64_table[(in[0] & 0x03) << 4];
            *pos++ = '=';
        } else {
            *pos++ = base64_table[((in[0] & 0x03) << 4) |
                                                  (in[1] >> 4)];
            *pos++ = base64_table[(in[1] & 0x0f) << 2];
        }

        *pos++ = '=';
        line_len += 4;
    }

    if (mode > 2 && line_len) {
        *pos++ = '\n';
    }

    *pos = '\0';

    if (out_len) {
        *out_len = pos - out;
    }

    return out;
}


/**
 * base64_decode - Base64 decode
 * @src: Data to be decoded
 * @len: Length of the data to be decoded
 * @out_len: Pointer to output length variable
 * Returns: Allocated buffer of out_len bytes of decoded data,
 * or %NULL on failure
 *
 * Caller is responsible for freeing the returned buffer.
 */

unsigned char* base64_decode(const unsigned char* src, size_t len,
                             size_t* out_len) {
    unsigned char dtable[256], *out, *pos, block[4], tmp;
    size_t i, count, olen;
    int pad = 0;

    memset(dtable, 0x80, 256);

    for (i = 0; i < sizeof(base64_table) - 1; i++) {
        dtable[base64_table[i]] = (unsigned char) i;
    }

    dtable[(unsigned char)'='] = 0;

    count = 0;

    for (i = 0; i < len; i++) {
        if (dtable[src[i]] != 0x80) {
            count++;
        }
    }

    if (count == 0 || count % 4) {
        return NULL;
    }

    olen = count / 4 * 3;
    pos = out = (unsigned char*)malloc(olen);

    if (out == NULL) {
        return NULL;
    }

    count = 0;

    for (i = 0; i < len; i++) {
        tmp = dtable[src[i]];

        if (tmp == 0x80) {
            continue;
        }

        if (src[i] == '=') {
            pad++;
        }

        block[count] = tmp;
        count++;

        if (count == 4) {
            *pos++ = (block[0] << 2) | (block[1] >> 4);
            *pos++ = (block[1] << 4) | (block[2] >> 2);
            *pos++ = (block[2] << 6) | block[3];
            count = 0;

            if (pad) {
                if (pad == 1) {
                    pos--;
                } else if (pad == 2) {
                    pos -= 2;
                } else {
                    /* Invalid padding */
                    free(out);
                    return NULL;
                }

                break;
            }
        }
    }

    *out_len = pos - out;
    return out;
}

#ifndef NO_LZMA

/**
 * @brief Easylzma compression interface
 */

struct dataStream {
    const unsigned char* inData;
    size_t inLen;
    size_t consumed;    /* tracks how many input bytes were read (for multi-member lzip) */

    unsigned char* outData;
    size_t outLen;
};

/**
 * @brief Easylzma input callback function
 */

static int
inputCallback(void* ctx, void* buf, size_t* size) {
    size_t rd = 0;
    struct dataStream* ds = (struct dataStream*) ctx;
    assert(ds != NULL);

    rd = (ds->inLen < *size) ? ds->inLen : *size;

    if (rd > 0) {
        memcpy(buf, (void*) ds->inData, rd);
        ds->inData += rd;
        ds->inLen -= rd;
        ds->consumed += rd;
    }

    *size = rd;

    return 0;
}

/**
 * @brief Easylzma output callback function
 */

static size_t
outputCallback(void* ctx, const void* buf, size_t size) {
    struct dataStream* ds = (struct dataStream*) ctx;
    assert(ds != NULL);

    if (size > 0) {
        unsigned char* tmp = (unsigned char*)realloc(ds->outData, ds->outLen + size);

        if (tmp == NULL) {
            /* realloc failed — preserve existing data pointer for caller to free */
            return 0;
        }

        ds->outData = tmp;
        memcpy((void*) (ds->outData + ds->outLen), buf, size);
        ds->outLen += size;
    }

    return size;
}

/**
 * @brief Easylzma interface to perform compression
 *
 * @param[in] format: output format (0 for lzip format, 1 for lzma-alone format)
 * @param[in] inData: input stream buffer pointer
 * @param[in] inLen: input stream buffer length
 * @param[in] outData: output stream buffer pointer
 * @param[in] outLen: output stream buffer length
 * @param[in] level: positive number: use default compression level (5);
 *             negative interger: set compression level (-1, less, to -9, more compression)
 * @return return the fine grained lzma error code.
 */

int
simpleCompress(elzma_file_format format, const unsigned char* inData,
               size_t inLen, unsigned char** outData,
               size_t* outLen, int level, int nthread) {
    int rc;
    elzma_compress_handle hand;

    /* allocate compression handle */
    hand = elzma_compress_alloc();

    if (hand == NULL) {
        return ELZMA_E_COMPRESS_ERROR;
    }

    /* set thread count (clamped to 1–2 by SDK; effective only with COMPRESS_MF_MT) */
    elzma_compress_set_numthreads(hand, nthread);

    rc = elzma_compress_config(hand, ELZMA_LC_DEFAULT,
                               ELZMA_LP_DEFAULT, ELZMA_PB_DEFAULT,
                               ((level > 0) ? 5 : -level), (1 << 20) /* 1mb */,
                               format, inLen);

    if (rc != ELZMA_E_OK) {
        elzma_compress_free(&hand);
        return rc;
    }

    /* now run the compression */
    {
        struct dataStream ds;
        ds.inData = inData;
        ds.inLen = inLen;
        ds.consumed = 0;
        ds.outData = NULL;
        ds.outLen = 0;

        rc = elzma_compress_run(hand, inputCallback, (void*) &ds,
                                outputCallback, (void*) &ds,
                                NULL, NULL);

        if (rc != ELZMA_E_OK) {
            if (ds.outData != NULL) {
                free(ds.outData);
            }

            elzma_compress_free(&hand);
            return rc;
        }

        *outData = ds.outData;
        *outLen = ds.outLen;
    }

    elzma_compress_free(&hand);

    return rc;
}


/**
 * @brief Easylzma interface to perform decompression
 *
 * @param[in] format: output format (0 for lzip format, 1 for lzma-alone format)
 * @param[in] inData: input stream buffer pointer
 * @param[in] inLen: input stream buffer length
 * @param[in] outData: output stream buffer pointer
 * @param[in] outLen: output stream buffer length
 * @return return the fine grained lzma error code.
 */

int
simpleDecompress(elzma_file_format format, const unsigned char* inData,
                 size_t inLen, unsigned char** outData,
                 size_t* outLen, size_t* consumed) {
    int rc;
    elzma_decompress_handle hand;

    hand = elzma_decompress_alloc();

    if (hand == NULL) {
        return ELZMA_E_DECOMPRESS_ERROR;
    }

    /* now run the decompression */
    {
        struct dataStream ds;
        ds.inData = inData;
        ds.inLen = inLen;
        ds.consumed = 0;
        ds.outData = NULL;
        ds.outLen = 0;

        rc = elzma_decompress_run(hand, inputCallback, (void*) &ds,
                                  outputCallback, (void*) &ds, format);

        if (consumed != NULL) {
            *consumed = ds.consumed;
        }

        if (rc != ELZMA_E_OK) {
            if (ds.outData != NULL) {
                free(ds.outData);
            }

            elzma_decompress_free(&hand);
            return rc;
        }

        elzma_decompress_free(&hand);

        *outData = ds.outData;
        *outLen = ds.outLen;
    }

    return rc;
}

#ifdef ZMAT_USE_LZMA_SDK

/* -----------------------------------------------------------------------
 * XZ stream wrappers — ISeqOutStream / ISeqInStream must have the
 * vtable function pointer as their FIRST field (C-style interface).
 * ----------------------------------------------------------------------- */

typedef struct {
    ISeqOutStream   vt;  /* first field — SDK casts the pointer to ISeqOutStreamPtr */
    struct dataStream* ds;
} ZmatXzOutStream;

typedef struct {
    ISeqInStream    vt;  /* first field */
    struct dataStream* ds;
} ZmatXzInStream;

static size_t zmat_xz_write(ISeqOutStreamPtr p, const void* buf, size_t size) {
    ZmatXzOutStream* s = (ZmatXzOutStream*)(void*)p;
    return outputCallback(s->ds, buf, size);
}

static SRes zmat_xz_read(ISeqInStreamPtr p, void* buf, size_t* size) {
    ZmatXzInStream* s = (ZmatXzInStream*)(void*)p;
    return (SRes)inputCallback(s->ds, buf, size);
}

/**
 * @brief XZ compression using LZMA2 with native multi-thread block encoding
 */
int
xzCompress(const unsigned char* inData, size_t inLen,
           unsigned char** outData, size_t* outLen,
           int level, int nthread) {
    CXzProps props;
    CXzEncHandle enc;
    SRes rc;
    struct dataStream ds;
    ZmatXzOutStream outStream;
    ZmatXzInStream  inStream;

    XzProps_Init(&props);
    props.lzma2Props.lzmaProps.level      = (level > 0) ? 5 : (-level);
    props.lzma2Props.lzmaProps.numThreads = 1;              /* no match-finder MT: all parallelism at block level */
    props.lzma2Props.numBlockThreads_Max  = (int)nthread;   /* block-level MT */
    /* explicit block size: split input evenly across threads, 1 MB minimum.
     * avoids the default 128 MB auto block size (dictSize*4 at level 5)
     * which leaves small inputs as a single solid block with zero parallelism. */
    {
        size_t blk = (inLen + (size_t)nthread - 1) / (size_t)nthread;

        if (blk < (1u << 20)) {
            blk = (1u << 20);
        }

        props.lzma2Props.blockSize = (UInt64)blk;
    }
    props.checkId = XZ_CHECK_CRC32;

    ds.inData   = inData;
    ds.inLen    = inLen;
    ds.consumed = 0;
    ds.outData  = NULL;
    ds.outLen   = 0;

    outStream.vt.Write = zmat_xz_write;
    outStream.ds       = &ds;
    inStream.vt.Read   = zmat_xz_read;
    inStream.ds        = &ds;

    enc = XzEnc_Create(&g_Alloc, &g_BigAlloc);

    if (!enc) {
        return SZ_ERROR_MEM;
    }

    rc = XzEnc_SetProps(enc, &props);

    if (rc == SZ_OK) {
        XzEnc_SetDataSize(enc, (UInt64)inLen);
        rc = XzEnc_Encode(enc, &outStream.vt, &inStream.vt, NULL);
    }

    XzEnc_Destroy(enc);

    if (rc != SZ_OK) {
        free(ds.outData);
        return rc;
    }

    *outData = ds.outData;
    *outLen  = ds.outLen;
    return SZ_OK;
}

/**
 * @brief XZ decompression using XzUnpacker streaming decoder
 */
int
xzDecompress(const unsigned char* inData, size_t inLen,
             unsigned char** outData, size_t* outLen) {
    CXzUnpacker xz;
    ECoderStatus status = CODER_STATUS_NOT_SPECIFIED;
    SRes rc = SZ_OK;
    unsigned char* accum = NULL;
    size_t total = 0;
    const Byte* src = (const Byte*)inData;
    SizeT srcLeft = (SizeT)inLen;

#define XZ_DECODE_BUF 65536
    Byte outBuf[XZ_DECODE_BUF];

    XzUnpacker_Construct(&xz, &g_Alloc);
    XzUnpacker_Init(&xz);

    while (srcLeft > 0 || status == CODER_STATUS_NOT_FINISHED) {
        SizeT destLen = XZ_DECODE_BUF;
        SizeT srcUsed = srcLeft;

        rc = XzUnpacker_Code(&xz, outBuf, &destLen, src, &srcUsed,
                             (srcLeft == 0) ? 1 : 0,
                             CODER_FINISH_ANY, &status);

        if (rc != SZ_OK) {
            break;
        }

        if (destLen > 0) {
            if (destLen > ZMAT_MAX_ALLOC - total) {
                rc = SZ_ERROR_MEM;
                break;
            }

            unsigned char* tmp = (unsigned char*)realloc(accum, total + destLen);

            if (!tmp) {
                rc = SZ_ERROR_MEM;
                break;
            }

            accum = tmp;
            memcpy(accum + total, outBuf, destLen);
            total += destLen;
        }

        src     += srcUsed;
        srcLeft -= srcUsed;

        if (status == CODER_STATUS_FINISHED_WITH_MARK) {
            break;
        }

        if (srcUsed == 0 && destLen == 0) {
            break;    /* no progress — avoid infinite loop */
        }
    }

    if (rc == SZ_OK && !XzUnpacker_IsStreamWasFinished(&xz)) {
        rc = SZ_ERROR_DATA;
    }

    XzUnpacker_Free(&xz);

    if (rc != SZ_OK) {
        free(accum);
        return rc;
    }

    *outData = accum;
    *outLen  = total;
    return SZ_OK;
}

/* -----------------------------------------------------------------------
 * Option 3: parallel lzip — compress chunks independently, concatenate
 * ----------------------------------------------------------------------- */

#ifndef _WIN32

typedef struct {
    const unsigned char* in;
    size_t               inLen;
    unsigned char*       out;
    size_t               outLen;
    int                  level;
    int                  rc;
} LzipChunk;

static void* lzip_compress_chunk(void* arg) {
    LzipChunk* c = (LzipChunk*)arg;
    c->rc = simpleCompress(ELZMA_lzip, c->in, c->inLen,
                           &c->out, &c->outLen, c->level, 1);

    /* Upgrade v0 → lzip v1: patch version byte (byte[4]) and append an
     * 8-byte member_size field after the standard 12-byte footer.
     * The v0 decompressor ignores the version byte and reads only 12 footer
     * bytes, so v1 members are backward-compatible with the existing code.
     * Backward-scanning the member_size fields lets the decompressor locate
     * each member boundary precisely, fixing the consumed-overshoot bug. */
    if (c->rc == ELZMA_E_OK && c->out != NULL && c->outLen > 18) {
        size_t v1_size = c->outLen + 8;
        unsigned char* tmp = (unsigned char*)realloc(c->out, v1_size);

        if (tmp) {
            int k;
            c->out    = tmp;
            c->out[4] = 1;    /* version 1 */

            /* write member_size as little-endian uint64: widen first, since a 32-bit
             * size_t shifted by 32 or more is undefined */
            for (k = 0; k < 8; k++) {
                c->out[c->outLen + k] = (unsigned char)((unsigned long long)v1_size >> (8 * k));
            }

            c->outLen = v1_size;
        }

        /* if realloc fails, leave as v0 — single-member fallback still works */
    }

    return NULL;
}

int
simpleCompressLzipMT(const unsigned char* inData, size_t inLen,
                     unsigned char** outData, size_t* outLen,
                     int level, int nthread) {
    if (nthread <= 1 || inLen == 0) {
        return simpleCompress(ELZMA_lzip, inData, inLen,
                              outData, outLen, level, 1);
    }

    size_t chunk = (inLen + (size_t)nthread - 1) / (size_t)nthread;

    /* Require at least 1 KB per chunk to make parallelism worthwhile.
     * For small inputs, fall back to single-thread (produces standard v0). */
    if (chunk < 1024) {
        return simpleCompress(ELZMA_lzip, inData, inLen,
                              outData, outLen, level, 1);
    }

    LzipChunk*  chunks  = (LzipChunk*)calloc((size_t)nthread, sizeof(LzipChunk));
    pthread_t*  threads = (pthread_t*)calloc((size_t)nthread, sizeof(pthread_t));

    if (!chunks || !threads) {
        free(chunks);
        free(threads);
        return ELZMA_E_COMPRESS_ERROR;
    }

    int i;

    for (i = 0; i < nthread; i++) {
        chunks[i].in    = inData + (size_t)i * chunk;
        chunks[i].inLen = ((size_t)i == (size_t)nthread - 1)
                          ? (inLen - (size_t)i * chunk) : chunk;
        chunks[i].level = level;

        if (pthread_create(&threads[i], NULL, lzip_compress_chunk, &chunks[i]) != 0) {
            /* join already-started threads and clean up */
            int j;

            for (j = 0; j < i; j++) {
                pthread_join(threads[j], NULL);
                free(chunks[j].out);
            }

            free(chunks);
            free(threads);
            return ELZMA_E_COMPRESS_ERROR;
        }
    }

    size_t total = 0;
    int rc = ELZMA_E_OK;

    for (i = 0; i < nthread; i++) {
        pthread_join(threads[i], NULL);

        if (chunks[i].rc != ELZMA_E_OK) {
            rc = chunks[i].rc;
        }

        total += chunks[i].outLen;
    }

    if (rc != ELZMA_E_OK) {
        for (i = 0; i < nthread; i++) {
            free(chunks[i].out);
        }

        free(chunks);
        free(threads);
        return rc;
    }

    unsigned char* buf = (unsigned char*)malloc(total);

    if (!buf) {
        for (i = 0; i < nthread; i++) {
            free(chunks[i].out);
        }

        free(chunks);
        free(threads);
        return ELZMA_E_COMPRESS_ERROR;
    }

    size_t pos = 0;

    for (i = 0; i < nthread; i++) {
        memcpy(buf + pos, chunks[i].out, chunks[i].outLen);
        free(chunks[i].out);
        pos += chunks[i].outLen;
    }

    free(chunks);
    free(threads);
    *outData = buf;
    *outLen  = total;
    return ELZMA_E_OK;
}

#endif  /* !_WIN32 */
#endif  /* ZMAT_USE_LZMA_SDK */

#endif

#ifdef NO_ZLIB
/*
 * miniz based gzip compression code was adapted based on the following
 * https://github.com/atheriel/fluent-bit/blob/8f0002b36601006240d50ea3c86769629d99b1e8/src/flb_gzip.c
 */

/*  Fluent Bit
 *  ==========
 *  Copyright (C) 2019-2020 The Fluent Bit Authors
 *  Copyright (C) 2015-2018 Treasure Data Inc.
 *
 *  Licensed under the Apache License, Version 2.0 (the "License");
 *  you may not use this file except in compliance with the License.
 *  You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 */

typedef enum {
    FTEXT    = 1,
    FHCRC    = 2,
    FEXTRA   = 4,
    FNAME    = 8,
    FCOMMENT = 16
} miniz_tinf_gzip_flag;

static unsigned int read_le16(const unsigned char* p) {
    return ((unsigned int) p[0]) | ((unsigned int) p[1] << 8);
}

static unsigned int read_le32(const unsigned char* p) {
    return ((unsigned int) p[0])
           | ((unsigned int) p[1] << 8)
           | ((unsigned int) p[2] << 16)
           | ((unsigned int) p[3] << 24);
}

/* Uncompress (inflate) GZip data */
int miniz_gzip_uncompress(void* in_data, size_t in_len,
                          void** out_data, size_t* out_len) {
    int status;
    unsigned char* p;
    void* out_buf;
    size_t out_size = 0;
    void* zip_data;
    size_t zip_len;
    unsigned char flg;
    unsigned int xlen, hcrc;
    unsigned int dlen, crc;
    mz_ulong crc_out;
    mz_stream stream;
    const unsigned char* start;

    *out_data = NULL;
    *out_len = 0;

    /* Minimal length: header + crc32 */
    if (in_len < 18) {
        return -1;
    }

    /* Magic bytes */
    p = (unsigned char*)in_data;

    if (p[0] != 0x1F || p[1] != 0x8B) {
        return -2;
    }

    if (p[2] != 8) {
        return -3;
    }

    /* Flag byte */
    flg = p[3];

    /* Reserved bits */
    if (flg & 0xE0) {
        return -4;
    }

    /* Skip base header of 10 bytes */
    start = p + GZIP_HEADER_SIZE;

    /* Skip extra data if present */
    if (flg & FEXTRA) {
        if (start + 2 > p + in_len) {
            return -5;
        }

        xlen = read_le16(start);

        if (xlen > in_len - (start - p) - 2) {
            return -5;
        }

        start += xlen + 2;
    }

    /* Skip file name if present */
    if (flg & FNAME) {
        do {
            if (start - p >= (ptrdiff_t)in_len) {
                return -6;
            }
        } while (*start++);
    }

    /* Skip file comment if present */
    if (flg & FCOMMENT) {
        do {
            if (start - p >= (ptrdiff_t)in_len) {
                return -6;
            }
        } while (*start++);
    }

    /* Check header crc if present */
    if (flg & FHCRC) {
        if (start - p > (ptrdiff_t)(in_len - 2)) {
            return -7;
        }

        hcrc = read_le16(start);
        crc = mz_crc32(MZ_CRC32_INIT, p, start - p) & 0x0000FFFF;

        if (hcrc != crc) {
            return -8;
        }

        start += 2;
    }

    /* Get decompressed length */
    dlen = read_le32(&p[in_len - 4]);

    /* Get CRC32 checksum of original data */
    crc = read_le32(&p[in_len - 8]);

    /* Decompress data */
    if ((p + in_len) - start < 8) {
        return -9;
    }

    /* Allocate outgoing buffer */
    out_buf = malloc(dlen);

    if (!out_buf) {
        return -10;
    }

    out_size = dlen;

    /* Map zip content */
    zip_data = (unsigned char*) start;
    zip_len = (p + in_len) - start - 8;

    memset(&stream, 0, sizeof(stream));
    stream.next_in = (unsigned char*)zip_data;
    stream.avail_in = zip_len;
    stream.next_out = (unsigned char*)out_buf;
    stream.avail_out = out_size;

    status = mz_inflateInit2(&stream, -Z_DEFAULT_WINDOW_BITS);

    if (status != MZ_OK) {
        free(out_buf);
        return -11;
    }

    status = mz_inflate(&stream, MZ_FINISH);

    if (status != MZ_STREAM_END) {
        mz_inflateEnd(&stream);
        free(out_buf);
        return -12;
    }

    if (stream.total_out != dlen) {
        mz_inflateEnd(&stream);
        free(out_buf);
        return -13;
    }

    /* terminate the stream, it's not longer required */
    mz_inflateEnd(&stream);

    /* Validate message CRC vs inflated data CRC */
    crc_out = mz_crc32(MZ_CRC32_INIT, (unsigned char*)out_buf, dlen);

    if (crc_out != crc) {
        free(out_buf);
        return -14;
    }

    /* set the uncompressed data */
    *out_len = dlen;
    *out_data = out_buf;

    return 0;
}
#endif


/***************************************************************************//**
 * labelac (experimental): a lossless codec for label arrays (segmentations,
 * parcellations, masks): 3-D neighbour contexts, adaptive counts and
 * interleaved rANS. The same format and bytes as jdai's src/labelac.cpp, which
 * documents the stream; in brief:
 *
 *   stream: 1, varint es, nx, ny, count, K, K values (es bytes each, ascending),
 *           then (K > 1) varint N, N uint32 final rANS states, uint16 words
 *   model:  element i's context is the symbols of i-1, i-nx and i-nx*ny (along
 *           x, y, z = the fastest, next and remaining dimensions; 0 outside);
 *           elements are coded in planes x+y+z, each plane with the counts from
 *           before it; a new context starts at 1 + 128 for each neighbour's label,
 *           a coded symbol adds 128, a context is halved while its total > 65535;
 *           tables f = 1 + c (65536-K) / T, the rest to the largest count
 *   coder:  rANS, states in [2^16, 2^32), 16-bit words, position j in lane j % N
 ******************************************************************************/

#define LAC_M      65536ULL
#define LAC_LOW    65536ULL
#define LAC_INC    128ULL
#define LAC_VOTE   128ULL
#define LAC_LIMIT  65535ULL
#define LAC_MAXSYM 65536
#define LAC_LANES  256

typedef struct {
    unsigned char* p;
    size_t n, cap;
} lac_buf;

static int lac_put(lac_buf* b, const void* src, size_t n) {
    if (b->n + n > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        unsigned char* q;

        while (cap < b->n + n) {
            cap *= 2;
        }

        q = (unsigned char*)realloc(b->p, cap);

        if (!q) {
            return -1;
        }

        b->p = q;
        b->cap = cap;
    }

    memcpy(b->p + b->n, src, n);
    b->n += n;
    return 0;
}

static int lac_varint(lac_buf* b, unsigned long long v) {
    unsigned char c[10];
    int k = 0;

    while (v >= 0x80) {
        c[k++] = (unsigned char)(v | 0x80);
        v >>= 7;
    }

    c[k++] = (unsigned char)v;
    return lac_put(b, c, (size_t)k);
}

static int lac_getvarint(const unsigned char* p, size_t n, size_t* at, unsigned long long* v) {
    int shift;
    *v = 0;

    for (shift = 0; shift < 64; shift += 7) {
        unsigned char c;

        if (*at >= n) {
            return -1;
        }

        c = p[(*at)++];
        *v |= (unsigned long long)(c & 0x7F) << shift;

        if (!(c & 0x80)) {
            return 0;
        }
    }

    return -1;
}

static unsigned long long lac_value(const unsigned char* p, int es) {
    unsigned long long v = 0;
    int b;

    for (b = 0; b < es; b++) {
        v |= (unsigned long long)p[b] << (8 * b);
    }

    return v;
}

/* the wavefront order: positions of each plane x+y+z, increasing index within it */
typedef struct {
    size_t nx, ny, count, nplane;
    size_t* order;                  /* position -> element */
    size_t* plane;                  /* plane t: positions [plane[t], plane[t+1]) */
} lac_geom;

static size_t lac_t(const lac_geom* g, size_t i) {
    return i % g->nx + (i / g->nx) % g->ny + i / (g->nx * g->ny);
}

static int lac_geom_init(lac_geom* g, size_t nx, size_t ny, size_t count) {
    size_t nz = count / (nx * ny), i, t;
    size_t* fill;
    g->nx = nx;
    g->ny = ny;
    g->count = count;
    g->nplane = (nx - 1) + (ny - 1) + (nz ? nz - 1 : 0) + 1;
    g->plane = (size_t*)calloc(g->nplane + 1, sizeof(size_t));
    g->order = (size_t*)malloc(count * sizeof(size_t));
    fill = (size_t*)malloc(g->nplane * sizeof(size_t));

    if (!g->plane || !g->order || !fill) {
        free(fill);
        return -1;
    }

    for (i = 0; i < count; i++) {
        g->plane[lac_t(g, i) + 1]++;
    }

    for (t = 1; t <= g->nplane; t++) {
        g->plane[t] += g->plane[t - 1];
    }

    memcpy(fill, g->plane, g->nplane * sizeof(size_t));

    for (i = 0; i < count; i++) {
        g->order[fill[lac_t(g, i)]++] = i;
    }

    free(fill);
    return 0;
}

static void lac_geom_free(lac_geom* g) {
    free(g->order);
    free(g->plane);
}

static void lac_context(const lac_geom* g, const unsigned int* sym, size_t i, unsigned int* l, unsigned int* u, unsigned int* f) {
    *l = (i % g->nx) ? sym[i - 1] : 0;
    *u = ((i / g->nx) % g->ny) ? sym[i - g->nx] : 0;
    *f = (i >= g->nx * g->ny) ? sym[i - g->nx * g->ny] : 0;
}

/* a context's counts for a large alphabet: only the symbols whose count is not 1 (a count of
   1 stays 1 when halved), ascending; its table: those symbols (and the one given the rounding
   rest) with their frequencies and their starts' excess over d per symbol before them */
#ifndef LAC_SPARSE_K
    #define LAC_SPARSE_K 256        /* alphabets larger than this keep sparse counts */
#endif

typedef struct {
    unsigned int n, cap;            /* symbols counted */
    unsigned int* sym;
    unsigned long long* cnt;
    unsigned int tn, tcap;          /* table entries */
    unsigned int* tsym;
    unsigned int* tfr;
    unsigned long long* texc;
    unsigned int d;                 /* the frequency of every other symbol */
} lac_row;

/* the adaptive counts of the contexts met so far, their per-plane tables */
typedef struct {
    unsigned int k;
    size_t nctx, cap;
    lac_row* rows;                  /* one per context (k > LAC_SPARSE_K), else: */
    unsigned long long* counts;     /* k per context */
    unsigned int* freq;             /* k per context */
    unsigned int* start;            /* k per context */
    size_t* stamp;                  /* the plane (+1) of a context's table */
    size_t* touch;                  /* the plane (+1) a context was last counted in */
    int* dense;                     /* context id -> index (small alphabets) */
    unsigned long long* hkeys;      /* open addressing (large alphabets): id + 1, 0 empty */
    unsigned int* hvals;
    size_t hcap;
    unsigned int* touched;
    size_t ntouched, touchcap;
} lac_model;

static int lac_model_init(lac_model* m, unsigned int k) {
    unsigned long long ids = (unsigned long long)k * k * k;
    memset(m, 0, sizeof(*m));
    m->k = k;

    if (k > LAC_SPARSE_K) {
        m->rows = (lac_row*)malloc(sizeof(lac_row));   /* (grown with the contexts) */

        if (!m->rows) {
            return -1;
        }
    }

    if (ids <= (1u << 22)) {
        size_t i;
        m->dense = (int*)malloc((size_t)ids * sizeof(int));

        if (!m->dense) {
            return -1;
        }

        for (i = 0; i < (size_t)ids; i++) {
            m->dense[i] = -1;
        }
    } else {
        m->hcap = 1u << 16;
        m->hkeys = (unsigned long long*)calloc(m->hcap, sizeof(unsigned long long));
        m->hvals = (unsigned int*)malloc(m->hcap * sizeof(unsigned int));

        if (!m->hkeys || !m->hvals) {
            return -1;
        }
    }

    return 0;
}

static void lac_model_free(lac_model* m) {
    size_t c;

    for (c = 0; m->rows && c < m->nctx; c++) {
        free(m->rows[c].sym);
        free(m->rows[c].cnt);
        free(m->rows[c].tsym);
        free(m->rows[c].tfr);
        free(m->rows[c].texc);
    }

    free(m->rows);
    free(m->counts);
    free(m->freq);
    free(m->start);
    free(m->stamp);
    free(m->touch);
    free(m->dense);
    free(m->hkeys);
    free(m->hvals);
    free(m->touched);
}

static size_t lac_hash(unsigned long long id, size_t cap) {
    id ^= id >> 33;
    id *= 0xff51afd7ed558ccdULL;
    id ^= id >> 33;
    return (size_t)(id & (cap - 1));
}

static int lac_hash_grow(lac_model* m) {
    size_t ncap = m->hcap * 2, i;
    unsigned long long* nk = (unsigned long long*)calloc(ncap, sizeof(unsigned long long));
    unsigned int* nv = (unsigned int*)malloc(ncap * sizeof(unsigned int));

    if (!nk || !nv) {
        free(nk);
        free(nv);
        return -1;
    }

    for (i = 0; i < m->hcap; i++) {
        if (m->hkeys[i]) {
            size_t h = lac_hash(m->hkeys[i] - 1, ncap);

            while (nk[h]) {
                h = (h + 1) & (ncap - 1);
            }

            nk[h] = m->hkeys[i];
            nv[h] = m->hvals[i];
        }
    }

    free(m->hkeys);
    free(m->hvals);
    m->hkeys = nk;
    m->hvals = nv;
    m->hcap = ncap;
    return 0;
}

/* a sparse row: symbol s's count (1 + inc when not counted before) raised by inc; -1: no memory */
static int lac_row_add(lac_row* r, unsigned int s, unsigned long long inc) {
    unsigned int lo = 0, hi = r->n;

    while (lo < hi) {
        unsigned int mid = (lo + hi) / 2;

        if (r->sym[mid] < s) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }

    if (lo < r->n && r->sym[lo] == s) {
        r->cnt[lo] += inc;
        return 0;
    }

    if (r->n == r->cap) {
        unsigned int cap = r->cap ? r->cap * 2 : 4;
        unsigned int* a = (unsigned int*)realloc(r->sym, cap * sizeof(unsigned int));
        unsigned long long* b;

        if (!a) {
            return -1;
        }

        r->sym = a;
        b = (unsigned long long*)realloc(r->cnt, cap * sizeof(unsigned long long));

        if (!b) {
            return -1;
        }

        r->cnt = b;
        r->cap = cap;
    }

    memmove(r->sym + lo + 1, r->sym + lo, (r->n - lo) * sizeof(unsigned int));
    memmove(r->cnt + lo + 1, r->cnt + lo, (r->n - lo) * sizeof(unsigned long long));
    r->sym[lo] = s;
    r->cnt[lo] = 1 + inc;
    r->n++;
    return 0;
}

/* the index of context (l, u, f), made (counts 1, plus the votes) when first met; -1: no memory */
static long long lac_ctx(lac_model* m, unsigned int l, unsigned int u, unsigned int f) {
    unsigned long long id = ((unsigned long long)l * m->k + u) * m->k + f;
    size_t h = 0, c, s;
    int* slot = NULL;
    unsigned long long* row;

    if (m->dense) {
        slot = &m->dense[id];

        if (*slot >= 0) {
            return *slot;
        }
    } else {
        h = lac_hash(id, m->hcap);

        while (m->hkeys[h]) {
            if (m->hkeys[h] == id + 1) {
                return m->hvals[h];
            }

            h = (h + 1) & (m->hcap - 1);
        }
    }

    if (m->nctx == m->cap && m->k > LAC_SPARSE_K) {
        size_t cap = m->cap ? m->cap * 2 : 1024;
        void *a = realloc(m->rows, cap * sizeof(lac_row)), *d, *e;

        if (!a) {
            return -1;
        }

        m->rows = (lac_row*)a;
        d = realloc(m->stamp, cap * sizeof(size_t));

        if (!d) {
            return -1;
        }

        m->stamp = (size_t*)d;
        e = realloc(m->touch, cap * sizeof(size_t));

        if (!e) {
            return -1;
        }

        m->touch = (size_t*)e;
        m->cap = cap;
    } else if (m->nctx == m->cap) {
        size_t cap = m->cap ? m->cap * 2 : 1024;
        void *a = realloc(m->counts, cap * m->k * sizeof(unsigned long long)), *b, *cc, *d, *e;

        if (!a) {
            return -1;
        }

        m->counts = (unsigned long long*)a;
        b = realloc(m->freq, cap * m->k * sizeof(unsigned int));

        if (!b) {
            return -1;
        }

        m->freq = (unsigned int*)b;
        cc = realloc(m->start, cap * m->k * sizeof(unsigned int));

        if (!cc) {
            return -1;
        }

        m->start = (unsigned int*)cc;
        d = realloc(m->stamp, cap * sizeof(size_t));

        if (!d) {
            return -1;
        }

        m->stamp = (size_t*)d;
        e = realloc(m->touch, cap * sizeof(size_t));

        if (!e) {
            return -1;
        }

        m->touch = (size_t*)e;
        m->cap = cap;
    }

    c = m->nctx++;

    if (m->rows) {
        lac_row* r = m->rows + c;
        memset(r, 0, sizeof(*r));

        if (lac_row_add(r, l, LAC_VOTE) || lac_row_add(r, u, LAC_VOTE) || lac_row_add(r, f, LAC_VOTE)) {
            return -1;
        }
    } else {
        row = m->counts + c * m->k;

        for (s = 0; s < m->k; s++) {
            row[s] = 1;
        }

        row[l] += LAC_VOTE;
        row[u] += LAC_VOTE;
        row[f] += LAC_VOTE;
    }
    m->stamp[c] = 0;
    m->touch[c] = 0;

    if (slot) {
        *slot = (int)c;
    } else {
        m->hkeys[h] = id + 1;
        m->hvals[h] = (unsigned int)c;

        if (m->nctx * 2 > m->hcap && lac_hash_grow(m)) {
            return -1;
        }
    }

    return (long long)c;
}

/* a sparse row's table: the same frequencies as the dense table below, for its counted
   symbols and the symbol given the rounding rest; d for every other symbol; -1: no memory */
static int lac_row_table(lac_row* r, unsigned int k) {
    unsigned long long tot = (unsigned long long)(k - r->n), sum, d, mx = 1, exc = 0;
    unsigned int i, big = 0, bigi = r->n, at;

    for (i = 0; i < r->n; i++) {
        tot += r->cnt[i];
    }

    /* the first symbol of the largest count: symbol 0 when every count is 1 */
    for (i = 0; i < r->n; i++) {
        if (r->cnt[i] > mx) {
            mx = r->cnt[i];
            big = r->sym[i];
            bigi = i;
        }
    }

    if (bigi == r->n && r->n && r->sym[0] == 0) {
        bigi = 0;   /* symbol 0, the big one, is counted (with 1) */
    }

    if (r->n + 1 > r->tcap) {
        unsigned int cap = r->cap + 1;
        unsigned int* a = (unsigned int*)realloc(r->tsym, cap * sizeof(unsigned int));
        unsigned int* b;
        unsigned long long* e;

        if (!a) {
            return -1;
        }

        r->tsym = a;
        b = (unsigned int*)realloc(r->tfr, cap * sizeof(unsigned int));

        if (!b) {
            return -1;
        }

        r->tfr = b;
        e = (unsigned long long*)realloc(r->texc, cap * sizeof(unsigned long long));

        if (!e) {
            return -1;
        }

        r->texc = e;
        r->tcap = cap;
    }

    d = 1 + (LAC_M - k) / tot;
    r->d = (unsigned int)d;
    sum = (unsigned long long)(k - r->n) * d;     /* the uncounted symbols */
    at = 0;

    if (bigi == r->n) {
        r->tsym[at] = 0;    /* symbol 0, uncounted, takes the rounding rest: an entry of its own */
        r->tfr[at++] = (unsigned int)d;
    }

    for (i = 0; i < r->n; i++) {
        r->tsym[at] = r->sym[i];
        r->tfr[at] = (unsigned int)(1 + r->cnt[i] * (LAC_M - k) / tot);
        sum += r->tfr[at++];
    }

    r->tn = at;

    for (i = 0; i < r->tn; i++) {
        if (r->tsym[i] == big) {
            r->tfr[i] += (unsigned int)(LAC_M - sum);
        }

        r->texc[i] = exc;
        exc += r->tfr[i] - d;
    }

    return 0;
}

/* the frequency and start of symbol s in sparse row r's table */
static void lac_row_fs(const lac_row* r, unsigned int s, unsigned int* f, unsigned int* st) {
    unsigned int lo = 0, hi = r->tn;

    while (lo < hi) {
        unsigned int mid = (lo + hi) / 2;

        if (r->tsym[mid] < s) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }

    *st = (unsigned int)((unsigned long long)s * r->d + (lo < r->tn ? r->texc[lo] : (r->tn ? r->texc[r->tn - 1] + r->tfr[r->tn - 1] - r->d : 0)));
    *f = (lo < r->tn && r->tsym[lo] == s) ? r->tfr[lo] : r->d;
}

/* the symbol whose interval in sparse row r's table holds slot */
static unsigned int lac_row_find(const lac_row* r, unsigned int k, unsigned int slot) {
    unsigned int lo = 0, hi = r->tn, b;
    unsigned long long base;

    /* the last table entry starting at or before slot */
    while (lo < hi) {
        unsigned int mid = (lo + hi) / 2;

        if ((unsigned long long)r->tsym[mid] * r->d + r->texc[mid] <= slot) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }

    if (lo == 0) {
        b = 0;
        base = 0;
    } else {
        unsigned long long s0 = (unsigned long long)r->tsym[lo - 1] * r->d + r->texc[lo - 1];

        if (slot < s0 + r->tfr[lo - 1]) {
            return r->tsym[lo - 1];
        }

        b = r->tsym[lo - 1] + 1;
        base = s0 + r->tfr[lo - 1];
    }

    b += (unsigned int)((slot - base) / r->d);
    return b < k ? b : k - 1;
}

/* context c's quantized table for plane t (once per plane); -1: no memory */
static int lac_table(lac_model* m, size_t c, size_t t) {
    const unsigned long long* row;
    unsigned int* fr;
    unsigned int* st;
    unsigned long long tot = 0, sum = 0;
    unsigned int s, big = 0, acc = 0;

    if (m->stamp[c] == t + 1) {
        return 0;
    }

    m->stamp[c] = t + 1;

    if (m->rows) {
        return lac_row_table(m->rows + c, m->k);
    }

    row = m->counts + c * m->k;
    fr = m->freq + c * m->k;
    st = m->start + c * m->k;

    for (s = 0; s < m->k; s++) {
        tot += row[s];
        big = row[s] > row[big] ? s : big;
    }

    for (s = 0; s < m->k; s++) {
        fr[s] = (unsigned int)(1 + row[s] * (LAC_M - m->k) / tot);
        sum += fr[s];
    }

    fr[big] += (unsigned int)(LAC_M - sum);

    for (s = 0; s < m->k; s++) {
        st[s] = acc;
        acc += fr[s];
    }

    return 0;
}

/* symbol s's frequency and start in context c's table */
static void lac_fs(const lac_model* m, size_t c, unsigned int s, unsigned int* f, unsigned int* st) {
    if (m->rows) {
        lac_row_fs(m->rows + c, s, f, st);
    } else {
        *f = m->freq[c * m->k + s];
        *st = m->start[c * m->k + s];
    }
}

/* the symbol of context c's table whose interval holds slot, its frequency and start */
static unsigned int lac_find(const lac_model* m, size_t c, unsigned int slot, unsigned int* f, unsigned int* st) {
    unsigned int s = 0;

    if (m->rows) {
        s = lac_row_find(m->rows + c, m->k, slot);
        lac_row_fs(m->rows + c, s, f, st);
        return s;
    }

    {
        const unsigned int* sr = m->start + c * m->k;

        while (s + 1 < m->k && sr[s + 1] <= slot) {
            s++;
        }

        *f = m->freq[c * m->k + s];
        *st = sr[s];
    }

    return s;
}

static int lac_add(lac_model* m, size_t c, unsigned int s, size_t t) {
    if (m->rows) {
        if (lac_row_add(m->rows + c, s, LAC_INC)) {
            return -1;
        }
    } else {
        m->counts[c * m->k + s] += LAC_INC;
    }

    if (m->touch[c] != t + 1) {
        m->touch[c] = t + 1;

        if (m->ntouched == m->touchcap) {
            size_t cap = m->touchcap ? m->touchcap * 2 : 1024;
            unsigned int* q = (unsigned int*)realloc(m->touched, cap * sizeof(unsigned int));

            if (!q) {
                return -1;
            }

            m->touched = q;
            m->touchcap = cap;
        }

        m->touched[m->ntouched++] = (unsigned int)c;
    }

    return 0;
}

/* after a plane: every context it counted halved while its total is above the limit */
static void lac_settle(lac_model* m) {
    size_t q;

    for (q = 0; q < m->ntouched && m->rows; q++) {
        lac_row* r = m->rows + m->touched[q];

        for (;;) {
            unsigned long long tot = (unsigned long long)(m->k - r->n), was = 0;
            unsigned int i;

            for (i = 0; i < r->n; i++) {
                tot += r->cnt[i];
            }

            if (tot <= LAC_LIMIT) {
                break;
            }

            for (i = 0; i < r->n; i++) {
                was += r->cnt[i] > 1;
                r->cnt[i] = (r->cnt[i] + 1) >> 1;
            }

            if (!was) {
                break;  /* every count is 1: nothing left to halve (k = 65536) */
            }
        }
    }

    for (q = 0; q < m->ntouched && !m->rows; q++) {
        unsigned long long* row = m->counts + (size_t)m->touched[q] * m->k;

        for (;;) {
            unsigned long long tot = 0;
            unsigned int s;

            for (s = 0; s < m->k; s++) {
                tot += row[s];
            }

            if (tot <= LAC_LIMIT || tot == m->k) {
                break;  /* (every count 1, k = 65536: nothing left to halve) */
            }

            for (s = 0; s < m->k; s++) {
                row[s] = (row[s] + 1) >> 1;
            }
        }
    }

    m->ntouched = 0;
}

static int lac_cmp_u64(const void* a, const void* b) {
    unsigned long long x = *(const unsigned long long*)a, y = *(const unsigned long long*)b;
    return x < y ? -1 : x > y;
}

/**
 * @brief labelac: compress n bytes of es-byte little-endian elements (es 1, 2, 4 or 8, at
 * most 65536 distinct values); nx the fastest-varying dimension, ny the next (a shape that
 * does not divide the element count is coded as one row). *out is malloc'ed.
 * @return 0, -1 bad input, -2 more than 65536 values, -3 no memory
 */
int zmat_labelac_encode(const unsigned char* p, size_t n, int es, size_t nx, size_t ny, unsigned char** out, size_t* outlen) {
    size_t count, i, j, t, nv = 0, N;
    unsigned long long* values = NULL;
    unsigned int* sym = NULL, *fq = NULL, *st = NULL, *cx = NULL;
    unsigned long long* state = NULL;
    unsigned short* words = NULL;
    size_t nwords = 0;
    lac_buf b = {NULL, 0, 0};
    lac_geom g = {0, 0, 0, 0, NULL, NULL};
    lac_model m;
    int err = 0, model = 0;
    unsigned int K;

    *out = NULL;
    *outlen = 0;

    if ((es != 1 && es != 2 && es != 4 && es != 8) || n % (size_t)es) {
        return -1;
    }

    count = n / (size_t)es;
    nx = nx ? nx : 1;
    ny = ny ? ny : 1;

    if (count && count % (nx * ny)) {
        nx = count;
        ny = 1;
    }

    sym = (unsigned int*)malloc((count ? count : 1) * sizeof(unsigned int));

    if (!sym) {
        return -3;
    }

    /* the distinct values, ascending: the symbols */
    if (es <= 2) {
        size_t tn = es == 1 ? 256 : 65536;
        unsigned int* index = (unsigned int*)malloc(tn * sizeof(unsigned int));
        values = (unsigned long long*)malloc(tn * sizeof(unsigned long long));

        if (!index || !values) {
            free(index);
            err = -3;
            goto done;
        }

        for (i = 0; i < tn; i++) {
            index[i] = 0xFFFFFFFFu;
        }

        for (i = 0; i < count; i++) {
            index[lac_value(p + i * es, es)] = 0;
        }

        for (i = 0; i < tn; i++) {
            if (index[i] == 0) {
                index[i] = (unsigned int)nv;
                values[nv++] = i;
            }
        }

        for (i = 0; i < count; i++) {
            sym[i] = index[lac_value(p + i * es, es)];
        }

        free(index);
    } else {
        values = (unsigned long long*)malloc((count ? count : 1) * sizeof(unsigned long long));

        if (!values) {
            err = -3;
            goto done;
        }

        for (i = 0; i < count; i++) {
            values[i] = lac_value(p + i * es, es);
        }

        qsort(values, count, sizeof(unsigned long long), lac_cmp_u64);

        for (i = 0; i < count; i++) {
            if (nv == 0 || values[i] != values[nv - 1]) {
                values[nv++] = values[i];
            }
        }

        if (nv > LAC_MAXSYM) {
            err = -2;
            goto done;
        }

        for (i = 0; i < count; i++) {
            unsigned long long v = lac_value(p + i * es, es);
            size_t lo = 0, hi = nv;

            while (lo < hi) {
                size_t mid = (lo + hi) / 2;

                if (values[mid] < v) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }

            sym[i] = (unsigned int)lo;
        }
    }

    K = (unsigned int)nv;
    {
        unsigned char one = 1;

        if (lac_put(&b, &one, 1) || lac_varint(&b, (unsigned long long)es) || lac_varint(&b, nx) || lac_varint(&b, ny) ||
                lac_varint(&b, count) || lac_varint(&b, nv)) {
            err = -3;
            goto done;
        }

        for (i = 0; i < nv; i++) {
            unsigned char v[8];
            int k;

            for (k = 0; k < es; k++) {
                v[k] = (unsigned char)(values[i] >> (8 * k));
            }

            if (lac_put(&b, v, (size_t)es)) {
                err = -3;
                goto done;
            }
        }
    }

    if (K <= 1 || count == 0) {
        goto done;
    }

    /* every position's frequency and start, plane by plane */
    fq = (unsigned int*)malloc(count * sizeof(unsigned int));
    st = (unsigned int*)malloc(count * sizeof(unsigned int));
    cx = (unsigned int*)malloc(count * sizeof(unsigned int));

    if (!fq || !st || !cx || lac_geom_init(&g, nx, ny, count) || lac_model_init(&m, K)) {
        err = -3;
        goto done;
    }

    model = 1;

    for (t = 0; t < g.nplane; t++) {
        for (j = g.plane[t]; j < g.plane[t + 1]; j++) {
            size_t e = g.order[j];
            unsigned int l, u, f, s = sym[e];
            long long c;
            lac_context(&g, sym, e, &l, &u, &f);
            c = lac_ctx(&m, l, u, f);

            if (c < 0 || lac_table(&m, (size_t)c, t)) {
                err = -3;
                goto done;
            }

            lac_fs(&m, (size_t)c, s, fq + j, st + j);
            cx[j] = (unsigned int)c;
        }

        for (j = g.plane[t]; j < g.plane[t + 1]; j++) {
            if (lac_add(&m, cx[j], sym[g.order[j]], t)) {
                err = -3;
                goto done;
            }
        }

        lac_settle(&m);
    }

    /* interleaved rANS, from the last position to the first */
    N = count >> 13;
    N = N < 1 ? 1 : (N > LAC_LANES ? LAC_LANES : N);
    state = (unsigned long long*)malloc(N * sizeof(unsigned long long));
    words = (unsigned short*)malloc(count * sizeof(unsigned short));

    if (!state || !words) {
        err = -3;
        goto done;
    }

    for (i = 0; i < N; i++) {
        state[i] = LAC_LOW;
    }

    for (j = count; j-- > 0;) {
        unsigned long long* x = state + j % N;
        unsigned long long f = fq[j];

        if (*x >= (f << 16)) {
            words[nwords++] = (unsigned short)(*x & 0xFFFF);
            *x >>= 16;
        }

        *x = (*x / f) * LAC_M + *x % f + st[j];
    }

    if (lac_varint(&b, N)) {
        err = -3;
        goto done;
    }

    for (i = 0; i < N; i++) {
        unsigned char v[4];
        v[0] = (unsigned char)state[i];
        v[1] = (unsigned char)(state[i] >> 8);
        v[2] = (unsigned char)(state[i] >> 16);
        v[3] = (unsigned char)(state[i] >> 24);

        if (lac_put(&b, v, 4)) {
            err = -3;
            goto done;
        }
    }

    for (i = nwords; i-- > 0;) {
        unsigned char v[2];
        v[0] = (unsigned char)words[i];
        v[1] = (unsigned char)(words[i] >> 8);

        if (lac_put(&b, v, 2)) {
            err = -3;
            goto done;
        }
    }

done:

    if (model) {
        lac_model_free(&m);
    }

    lac_geom_free(&g);
    free(values);
    free(sym);
    free(fq);
    free(st);
    free(cx);
    free(state);
    free(words);

    if (err) {
        free(b.p);
        return err;
    }

    *out = b.p;
    *outlen = b.n;
    return 0;
}

/**
 * @brief labelac: decompress a stream into its elements' bytes (*out malloc'ed)
 * @return 0, -1 a malformed stream, -3 no memory
 */
int zmat_labelac_decode(const unsigned char* p, size_t n, unsigned char** out, size_t* outlen) {
    size_t at = 1, i, j, t, N = 0;
    unsigned long long es, nx, ny, count, K, v;
    unsigned long long* values = NULL, *state = NULL;
    unsigned int* sym = NULL, *cx = NULL;
    unsigned char* o = NULL;
    lac_geom g = {0, 0, 0, 0, NULL, NULL};
    lac_model m;
    int err = 0, model = 0;

    *out = NULL;
    *outlen = 0;

    if (n >= 1 && p[0] == 2) {
        return zmat_slabelac_decode(p, n, out, outlen);   /* (version 2: slabelac) */
    }

    if (n < 1 || p[0] != 1 || lac_getvarint(p, n, &at, &es) || lac_getvarint(p, n, &at, &nx) || lac_getvarint(p, n, &at, &ny) ||
            lac_getvarint(p, n, &at, &count) || lac_getvarint(p, n, &at, &K)) {
        return -1;
    }

    if ((es != 1 && es != 2 && es != 4 && es != 8) || nx == 0 || ny == 0 || nx > (1ULL << 40) || ny > (1ULL << 40) ||
            (count && count % (nx * ny)) || K > LAC_MAXSYM || (count && K == 0) || count > (1ULL << 56) / es ||
            n - at < K * es) {
        return -1;
    }

    values = (unsigned long long*)malloc((K ? (size_t)K : 1) * sizeof(unsigned long long));
    o = (unsigned char*)malloc(count ? (size_t)(count * es) : 1);
    sym = (unsigned int*)calloc(count ? (size_t)count : 1, sizeof(unsigned int));

    if (!values || !o || !sym) {
        err = -3;
        goto done;
    }

    for (i = 0; i < (size_t)K; i++) {
        values[i] = lac_value(p + at, (int)es);
        at += (size_t)es;
    }

    if (K > 1 && count) {
        if (lac_getvarint(p, n, &at, &v) || v == 0 || v > count || (n - at) / 4 < v) {
            err = -1;
            goto done;
        }

        N = (size_t)v;
        state = (unsigned long long*)malloc(N * sizeof(unsigned long long));
        cx = (unsigned int*)malloc((size_t)count * sizeof(unsigned int));

        if (!state || !cx || lac_geom_init(&g, (size_t)nx, (size_t)ny, (size_t)count) || lac_model_init(&m, (unsigned int)K)) {
            err = -3;
            goto done;
        }

        model = 1;

        for (i = 0; i < N; i++) {
            state[i] = lac_value(p + at, 4);
            at += 4;
        }

        for (t = 0; t < g.nplane; t++) {
            for (j = g.plane[t]; j < g.plane[t + 1]; j++) {
                size_t e = g.order[j];
                unsigned int l, u, f, s = 0, slot, fr, sr;
                unsigned long long* x;
                long long c;
                lac_context(&g, sym, e, &l, &u, &f);
                c = lac_ctx(&m, l, u, f);

                if (c < 0 || lac_table(&m, (size_t)c, t)) {
                    err = -3;
                    goto done;
                }

                x = state + j % N;
                slot = (unsigned int)(*x & 0xFFFF);
                s = lac_find(&m, (size_t)c, slot, &fr, &sr);
                *x = fr * (*x >> 16) + slot - sr;

                if (*x < LAC_LOW) {
                    if (at + 2 > n) {
                        err = -1;
                        goto done;
                    }

                    *x = (*x << 16) | p[at] | ((unsigned long long)p[at + 1] << 8);
                    at += 2;
                }

                sym[e] = s;
                cx[j] = (unsigned int)c;
            }

            for (j = g.plane[t]; j < g.plane[t + 1]; j++) {
                if (lac_add(&m, cx[j], sym[g.order[j]], t)) {
                    err = -3;
                    goto done;
                }
            }

            lac_settle(&m);
        }
    }

    for (i = 0; i < (size_t)count; i++) {
        unsigned long long x = K ? values[sym[i]] : 0;
        int k;

        for (k = 0; k < (int)es; k++) {
            o[i * es + k] = (unsigned char)(x >> (8 * k));
        }
    }

done:

    if (model) {
        lac_model_free(&m);
    }

    lac_geom_free(&g);
    free(values);
    free(state);
    free(sym);
    free(cx);

    if (err) {
        free(o);
        return err;
    }

    *out = o;
    *outlen = (size_t)(count * es);
    return 0;
}


/***************************************************************************//**
 * slabelac (experimental): labelac for sparse labels, the stream's version 2 (the
 * same format and bytes as jdai's slabelac; src/labelac.cpp there documents it):
 *
 *   stream: 2, varint es, nx, ny, count, K, K values as in version 1, then (K > 1)
 *           varint b (the blocks' edge is 2^b, b = 2), varint N, N uint32 states,
 *           uint16 words: one rANS stream over the two passes below in turn
 *   blocks: the array's 2^b-edge blocks (cut short at the far edges) as a coarse
 *           nbx x nby x nbz array: a block's symbol is its elements' one symbol, or
 *           K when they differ; coded as version 1 codes an array, with K+1 symbols
 *   mixed:  then the elements of the blocks of symbol K, coded as version 1 codes
 *           an array (planes x+y+z, (L, U, F) contexts, K symbols, the counts
 *           updated after each plane) with the single-label blocks' elements left
 *           out: neither coded nor counted
 ******************************************************************************/

#define SLAC_BITS 2

/* the symbols of the elements, the values and the header (version v); 0 or an error */
static int lac_symbols(const unsigned char* p, size_t n, int es, size_t* nx, size_t* ny, unsigned char v, unsigned int** psym,
                       unsigned int* K, size_t* pcount, lac_buf* b) {
    size_t count, i, nv = 0;
    unsigned long long* values = NULL;
    unsigned int* sym;

    if ((es != 1 && es != 2 && es != 4 && es != 8) || n % (size_t)es) {
        return -1;
    }

    count = n / (size_t)es;
    *nx = *nx ? *nx : 1;
    *ny = *ny ? *ny : 1;

    if (count && count % (*nx * *ny)) {
        *nx = count;
        *ny = 1;
    }

    sym = (unsigned int*)malloc((count ? count : 1) * sizeof(unsigned int));

    if (!sym) {
        return -3;
    }

    if (es <= 2) {
        size_t tn = es == 1 ? 256 : 65536;
        unsigned int* index = (unsigned int*)malloc(tn * sizeof(unsigned int));
        values = (unsigned long long*)malloc(tn * sizeof(unsigned long long));

        if (!index || !values) {
            free(index);
            free(values);
            free(sym);
            return -3;
        }

        for (i = 0; i < tn; i++) {
            index[i] = 0xFFFFFFFFu;
        }

        for (i = 0; i < count; i++) {
            index[lac_value(p + i * es, es)] = 0;
        }

        for (i = 0; i < tn; i++) {
            if (index[i] == 0) {
                index[i] = (unsigned int)nv;
                values[nv++] = i;
            }
        }

        for (i = 0; i < count; i++) {
            sym[i] = index[lac_value(p + i * es, es)];
        }

        free(index);
    } else {
        values = (unsigned long long*)malloc((count ? count : 1) * sizeof(unsigned long long));

        if (!values) {
            free(sym);
            return -3;
        }

        for (i = 0; i < count; i++) {
            values[i] = lac_value(p + i * es, es);
        }

        qsort(values, count, sizeof(unsigned long long), lac_cmp_u64);

        for (i = 0; i < count; i++) {
            if (nv == 0 || values[i] != values[nv - 1]) {
                values[nv++] = values[i];
            }
        }

        if (nv > LAC_MAXSYM) {
            free(values);
            free(sym);
            return -2;
        }

        for (i = 0; i < count; i++) {
            unsigned long long x = lac_value(p + i * es, es);
            size_t lo = 0, hi = nv;

            while (lo < hi) {
                size_t mid = (lo + hi) / 2;

                if (values[mid] < x) {
                    lo = mid + 1;
                } else {
                    hi = mid;
                }
            }

            sym[i] = (unsigned int)lo;
        }
    }

    if (lac_put(b, &v, 1) || lac_varint(b, (unsigned long long)es) || lac_varint(b, *nx) || lac_varint(b, *ny) ||
            lac_varint(b, count) || lac_varint(b, nv)) {
        free(values);
        free(sym);
        return -3;
    }

    for (i = 0; i < nv; i++) {
        unsigned char c[8];
        int k;

        for (k = 0; k < es; k++) {
            c[k] = (unsigned char)(values[i] >> (8 * k));
        }

        if (lac_put(b, c, (size_t)es)) {
            free(values);
            free(sym);
            return -3;
        }
    }

    free(values);
    *psym = sym;
    *K = (unsigned int)nv;
    *pcount = count;
    return 0;
}

/* version 1's pass over an nx x ny x (count / nx ny) array of K symbols: the frequencies and
   starts of its positions, plane by plane, into fq and st from position *pos on (which it moves);
   with keep, only the elements i with keep[i] are coded and counted */
static int lac_pass_planes(const unsigned int* sym, size_t nx, size_t ny, size_t count, unsigned int K, const unsigned char* keep,
                           unsigned int* fq, unsigned int* st, size_t* pos) {
    lac_geom g = {0, 0, 0, 0, NULL, NULL};
    lac_model m;
    unsigned int* cx = (unsigned int*)malloc((count ? count : 1) * sizeof(unsigned int));
    size_t* ex = (size_t*)malloc((count ? count : 1) * sizeof(size_t));
    size_t t, j, base = *pos;
    int err = 0;

    if (!cx || !ex || lac_geom_init(&g, nx, ny, count)) {
        free(cx);
        free(ex);
        lac_geom_free(&g);
        return -3;
    }

    if (lac_model_init(&m, K)) {
        lac_model_free(&m);
        free(cx);
        free(ex);
        lac_geom_free(&g);
        return -3;
    }

    for (t = 0; t < g.nplane && !err; t++) {
        size_t p0 = *pos, q;

        for (j = g.plane[t]; j < g.plane[t + 1]; j++) {
            size_t e = g.order[j];
            unsigned int l, u, f, s = sym[e];
            long long c;

            if (keep && !keep[e]) {
                continue;
            }

            lac_context(&g, sym, e, &l, &u, &f);
            c = lac_ctx(&m, l, u, f);

            if (c < 0 || lac_table(&m, (size_t)c, t)) {
                err = -3;
                break;
            }

            lac_fs(&m, (size_t)c, s, fq + *pos, st + *pos);
            cx[*pos - base] = (unsigned int)c;
            ex[*pos - base] = e;
            (*pos)++;
        }

        for (q = p0; q < *pos && !err; q++) {
            if (lac_add(&m, cx[q - base], sym[ex[q - base]], t)) {
                err = -3;
            }
        }

        lac_settle(&m);
    }

    lac_model_free(&m);
    free(cx);
    free(ex);
    lac_geom_free(&g);
    return err;
}

/* slabelac's interleaved rANS of count positions' frequencies and starts, appended: N, states, words */
static int lac_rans(const unsigned int* fq, const unsigned int* st, size_t count, lac_buf* b) {
    size_t N = count >> 11, i, j, nwords = 0;   /* (slabelac: a lane per 2048 positions, at most 256) */
    unsigned long long* state;
    unsigned short* words;
    int err = 0;

    N = N < 1 ? 1 : (N > LAC_LANES ? LAC_LANES : N);
    state = (unsigned long long*)malloc(N * sizeof(unsigned long long));
    words = (unsigned short*)malloc((count ? count : 1) * sizeof(unsigned short));

    if (!state || !words) {
        free(state);
        free(words);
        return -3;
    }

    for (i = 0; i < N; i++) {
        state[i] = LAC_LOW;
    }

    for (j = count; j-- > 0;) {
        unsigned long long* x = state + j % N;
        unsigned long long f = fq[j];

        if (*x >= (f << 16)) {
            words[nwords++] = (unsigned short)(*x & 0xFFFF);
            *x >>= 16;
        }

        *x = (*x / f) * LAC_M + *x % f + st[j];
    }

    if (lac_varint(b, N)) {
        err = -3;
    }

    for (i = 0; i < N && !err; i++) {
        unsigned char v[4];
        v[0] = (unsigned char)state[i];
        v[1] = (unsigned char)(state[i] >> 8);
        v[2] = (unsigned char)(state[i] >> 16);
        v[3] = (unsigned char)(state[i] >> 24);
        err = lac_put(b, v, 4) ? -3 : 0;
    }

    for (i = nwords; i-- > 0 && !err;) {
        unsigned char v[2];
        v[0] = (unsigned char)words[i];
        v[1] = (unsigned char)(words[i] >> 8);
        err = lac_put(b, v, 2) ? -3 : 0;
    }

    free(state);
    free(words);
    return err;
}

/* slabelac's block grid: nb[0..2] blocks along x, y, z of an nx x ny x nz array */
static void slac_grid(size_t nx, size_t ny, size_t nz, unsigned int bits, size_t nb[3]) {
    nb[0] = ((nx - 1) >> bits) + 1;
    nb[1] = ((ny - 1) >> bits) + 1;
    nb[2] = ((nz - 1) >> bits) + 1;
}

/* each block's symbol: its elements' one symbol, or K when they differ */
static void slac_blocks(const unsigned int* sym, size_t nx, size_t ny, size_t nz, unsigned int bits, const size_t nb[3], unsigned int K,
                        unsigned int* block) {
    size_t bx, by, bz, x, y, z, q = 0;

    for (bz = 0; bz < nb[2]; bz++) {
        for (by = 0; by < nb[1]; by++) {
            for (bx = 0; bx < nb[0]; bx++, q++) {
                size_t x1 = (bx + 1) << bits, y1 = (by + 1) << bits, z1 = (bz + 1) << bits;
                unsigned int s = sym[((bz << bits) * ny + (by << bits)) * nx + (bx << bits)];
                x1 = x1 < nx ? x1 : nx;
                y1 = y1 < ny ? y1 : ny;
                z1 = z1 < nz ? z1 : nz;

                for (z = bz << bits; z < z1 && s != K; z++) {
                    for (y = by << bits; y < y1 && s != K; y++) {
                        for (x = bx << bits; x < x1; x++) {
                            if (sym[(z * ny + y) * nx + x] != s) {
                                s = K;
                                break;
                            }
                        }
                    }
                }

                block[q] = s;
            }
        }
    }
}

/* keep[i]: whether element i is in a mixed block (block symbol K) */
static void slac_keep(size_t nx, size_t ny, size_t nz, unsigned int bits, const size_t nb[3], const unsigned int* block, unsigned int K,
                      unsigned char* keep) {
    size_t x, y, z, i = 0;

    for (z = 0; z < nz; z++) {
        for (y = 0; y < ny; y++) {
            const unsigned int* row = block + ((z >> bits) * nb[1] + (y >> bits)) * nb[0];

            for (x = 0; x < nx; x++, i++) {
                keep[i] = row[x >> bits] == K;
            }
        }
    }
}

/**
 * @brief slabelac: compress n bytes of es-byte little-endian elements, as zmat_labelac_encode
 * takes them; *out is malloc'ed. @return 0, -1 bad input, -2 more than 65536 values, -3 no memory
 */
int zmat_slabelac_encode(const unsigned char* p, size_t n, int es, size_t nx, size_t ny, unsigned char** out, size_t* outlen) {
    lac_buf b = {NULL, 0, 0};
    unsigned int* sym = NULL, *block = NULL, *fq = NULL, *st = NULL, K = 0;
    unsigned char* keep = NULL;
    size_t count = 0, nz, nb[3], nblocks, pos = 0;
    const unsigned int bits = SLAC_BITS;
    int err;

    *out = NULL;
    *outlen = 0;
    err = lac_symbols(p, n, es, &nx, &ny, 2, &sym, &K, &count, &b);

    if (err) {
        free(b.p);
        return err;
    }

    if (K <= 1 || count == 0) {
        goto done;
    }

    nz = count / (nx * ny);
    slac_grid(nx, ny, nz, bits, nb);
    nblocks = nb[0] * nb[1] * nb[2];
    block = (unsigned int*)malloc(nblocks * sizeof(unsigned int));
    fq = (unsigned int*)malloc((nblocks + count) * sizeof(unsigned int));
    st = (unsigned int*)malloc((nblocks + count) * sizeof(unsigned int));
    keep = (unsigned char*)malloc(count);

    if (!block || !fq || !st || !keep) {
        err = -3;
        goto done;
    }

    /* every block's symbol: its elements' one symbol, or K */
    slac_blocks(sym, nx, ny, nz, bits, nb, K, block);
    err = lac_pass_planes(block, nb[0], nb[1], nblocks, K + 1, NULL, fq, st, &pos);

    if (err) {
        goto done;
    }

    /* then the elements of the mixed blocks, in version 1's order */
    slac_keep(nx, ny, nz, bits, nb, block, K, keep);
    err = lac_pass_planes(sym, nx, ny, count, K, keep, fq, st, &pos);

    if (err || lac_varint(&b, bits)) {
        err = err ? err : -3;
        goto done;
    }

    err = lac_rans(fq, st, pos, &b);

done:
    free(sym);
    free(block);
    free(fq);
    free(st);
    free(keep);

    if (err) {
        free(b.p);
        return err;
    }

    *out = b.p;
    *outlen = b.n;
    return 0;
}

/* the rANS lanes being read */
typedef struct {
    const unsigned char* p;
    size_t n, at, N, j;
    unsigned long long* state;
} lac_reader;

/* the next position's symbol in context c's table; -1: the data ends early */
static long long lac_read(lac_reader* r, const lac_model* m, size_t c) {
    unsigned long long* x = r->state + r->j++ % r->N;
    unsigned int slot = (unsigned int)(*x & 0xFFFF), fr, sr, s;

    s = lac_find(m, c, slot, &fr, &sr);
    *x = fr * (*x >> 16) + slot - sr;

    if (*x < LAC_LOW) {
        if (r->at + 2 > r->n) {
            return -1;
        }

        *x = (*x << 16) | r->p[r->at] | ((unsigned long long)r->p[r->at + 1] << 8);
        r->at += 2;
    }

    return s;
}

/* version 1's decoding of an nx x ny x (count / nx ny) array of K symbols into sym, plane by
   plane; with keep, only the elements i with keep[i] (the others are known already); 0, -1 the data
   ends early, -3 no memory */
static int lac_decode_planes(unsigned int* sym, size_t nx, size_t ny, size_t count, unsigned int K, const unsigned char* keep, lac_reader* r) {
    lac_geom g = {0, 0, 0, 0, NULL, NULL};
    lac_model m;
    unsigned int* cx = (unsigned int*)malloc((count ? count : 1) * sizeof(unsigned int));
    size_t* ex = (size_t*)malloc((count ? count : 1) * sizeof(size_t));
    size_t t, j;
    int err = 0;

    if (!cx || !ex || lac_geom_init(&g, nx, ny, count)) {
        free(cx);
        free(ex);
        lac_geom_free(&g);
        return -3;
    }

    if (lac_model_init(&m, K)) {
        lac_model_free(&m);
        free(cx);
        free(ex);
        lac_geom_free(&g);
        return -3;
    }

    for (t = 0; t < g.nplane && !err; t++) {
        size_t nin = 0, q;

        for (j = g.plane[t]; j < g.plane[t + 1]; j++) {
            size_t e = g.order[j];
            unsigned int l, u, f;
            long long c, s;

            if (keep && !keep[e]) {
                continue;
            }

            lac_context(&g, sym, e, &l, &u, &f);
            c = lac_ctx(&m, l, u, f);

            if (c < 0 || lac_table(&m, (size_t)c, t)) {
                err = -3;
                break;
            }

            s = lac_read(r, &m, (size_t)c);

            if (s < 0) {
                err = -1;
                break;
            }

            sym[e] = (unsigned int)s;
            cx[nin] = (unsigned int)c;
            ex[nin++] = e;
        }

        for (q = 0; q < nin && !err; q++) {
            if (lac_add(&m, cx[q], sym[ex[q]], t)) {
                err = -3;
            }
        }

        lac_settle(&m);
    }

    lac_model_free(&m);
    free(cx);
    free(ex);
    lac_geom_free(&g);
    return err;
}

/**
 * @brief slabelac: decompress a version-2 stream into its elements' bytes (*out malloc'ed)
 * @return 0, -1 a malformed stream, -3 no memory
 */
int zmat_slabelac_decode(const unsigned char* p, size_t n, unsigned char** out, size_t* outlen) {
    size_t at = 1, i, nb[3], nblocks = 0, bx, by, bz, q, x, y, z, nz;
    unsigned long long es, nx, ny, count, K, v, bits = 0;
    unsigned long long* values = NULL;
    unsigned int* sym = NULL, *block = NULL;
    unsigned char* o = NULL, *keep = NULL;
    lac_reader r = {p, n, 0, 0, 0, NULL};
    int err = 0;

    *out = NULL;
    *outlen = 0;

    if (n < 1 || p[0] != 2 || lac_getvarint(p, n, &at, &es) || lac_getvarint(p, n, &at, &nx) || lac_getvarint(p, n, &at, &ny) ||
            lac_getvarint(p, n, &at, &count) || lac_getvarint(p, n, &at, &K)) {
        return -1;
    }

    if ((es != 1 && es != 2 && es != 4 && es != 8) || nx == 0 || ny == 0 || nx > (1ULL << 40) || ny > (1ULL << 40) ||
            (count && count % (nx * ny)) || K > LAC_MAXSYM || (count && K == 0) || count > (1ULL << 56) / es ||
            n - at < K * es) {
        return -1;
    }

    values = (unsigned long long*)malloc((K ? (size_t)K : 1) * sizeof(unsigned long long));
    o = (unsigned char*)malloc(count ? (size_t)(count * es) : 1);
    sym = (unsigned int*)calloc(count ? (size_t)count : 1, sizeof(unsigned int));

    if (!values || !o || !sym) {
        err = -3;
        goto done;
    }

    for (i = 0; i < (size_t)K; i++) {
        values[i] = lac_value(p + at, (int)es);
        at += (size_t)es;
    }

    if (K > 1 && count) {
        nz = (size_t)(count / (nx * ny));

        if (lac_getvarint(p, n, &at, &bits) || bits > 6) {
            err = -1;
            goto done;
        }

        slac_grid((size_t)nx, (size_t)ny, nz, (unsigned int)bits, nb);
        nblocks = nb[0] * nb[1] * nb[2];

        if (lac_getvarint(p, n, &at, &v) || v == 0 || v > count + nblocks || (n - at) / 4 < v) {
            err = -1;
            goto done;
        }

        r.N = (size_t)v;
        r.state = (unsigned long long*)malloc(r.N * sizeof(unsigned long long));
        block = (unsigned int*)malloc(nblocks * sizeof(unsigned int));
        keep = (unsigned char*)malloc((size_t)count);

        if (!r.state || !block || !keep) {
            err = -3;
            goto done;
        }

        for (i = 0; i < r.N; i++) {
            r.state[i] = lac_value(p + at, 4);
            at += 4;
        }

        r.at = at;

        /* the block pass: version 1 over the block grid, K + 1 symbols */
        err = lac_decode_planes(block, nb[0], nb[1], nblocks, (unsigned int)K + 1, NULL, &r);

        if (err) {
            goto done;
        }

        /* the single-label blocks' elements */
        for (q = 0, bz = 0; bz < nb[2]; bz++) {
            for (by = 0; by < nb[1]; by++) {
                for (bx = 0; bx < nb[0]; bx++, q++) {
                    size_t x1 = (bx + 1) << bits, y1 = (by + 1) << bits, z1 = (bz + 1) << bits;

                    if (block[q] == K) {
                        continue;
                    }

                    x1 = x1 < nx ? x1 : (size_t)nx;
                    y1 = y1 < ny ? y1 : (size_t)ny;
                    z1 = z1 < nz ? z1 : nz;

                    for (z = bz << bits; z < z1; z++) {
                        for (y = by << bits; y < y1; y++) {
                            for (x = bx << bits; x < x1; x++) {
                                sym[(z * ny + y) * nx + x] = block[q];
                            }
                        }
                    }
                }
            }
        }

        /* then the mixed blocks' elements, in version 1's order */
        slac_keep((size_t)nx, (size_t)ny, nz, (unsigned int)bits, nb, block, (unsigned int)K, keep);
        err = lac_decode_planes(sym, (size_t)nx, (size_t)ny, (size_t)count, (unsigned int)K, keep, &r);

        if (err) {
            goto done;
        }
    }

    for (i = 0; i < (size_t)count; i++) {
        unsigned long long xv = K ? values[sym[i]] : 0;
        int k;

        for (k = 0; k < (int)es; k++) {
            o[i * es + k] = (unsigned char)(xv >> (8 * k));
        }
    }

done:
    free(values);
    free(r.state);
    free(sym);
    free(block);
    free(keep);

    if (err) {
        free(o);
        return err;
    }

    *out = o;
    *outlen = (size_t)(count * es);
    return 0;
}
