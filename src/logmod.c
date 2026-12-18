#include "logmod.h"
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#include <io.h>
#define thread_t HANDLE
#define lock_t CRITICAL_SECTION
#define initlock(f) InitializeCriticalSection(f)
#define lock(f) EnterCriticalSection(f)
#define unlock(f) LeaveCriticalSection(f)
#define FILEPATHSEP '\\'
#else
#include <unistd.h>
#define thread_t pthread_t
#define lock_t pthread_mutex_t
#define initlock(f) pthread_mutex_init(f, NULL)
#define lock(f) pthread_mutex_lock(f)
#define unlock(f) pthread_mutex_unlock(f)
#define FILEPATHSEP '/'
#endif

#define INT_SWAP_TRAC 86400.0 /* swap interval of trace file (s) */

/* 缓冲区与单条日志上限 */
#define TRACE_BUFF_SIZE (8 * 1024)  /* 8KB 内存缓冲 */
#define TRACE_LINE_SIZE 256         /* 单条日志最大长度（含 '\0'） */

/* debug trace functions -----------------------------------------------------*/
#ifdef NTRACE
extern void traceopen(const char *file) {}
extern void traceclose(void) {}
extern void tracelevel(int level) {}
extern void tracesetsize(int maxM) {}
extern void trace(int level, const char *format, ...) {}
extern void tracet(int level, const char *format, ...) {}
extern void tracemat(int level, const double *A, int n, int m, int p, int q) {}
extern void traceb(int level, const uint8_t *p, int n) {}

#else

static FILE  *fp_trace      = NULL;
static char   file_trace[1024];
static int    level_trace   = 0;
static time_t time_trace    = {0};
static lock_t lock_trace;

/* 缓冲区 */
static char   trace_buff[TRACE_BUFF_SIZE];
static size_t trace_buff_len = 0;

/* 轮转状态：max_size == 0 表示不限制 */
static long trace_max_size  = 0;
static long trace_write_pos = 0;
static long trace_pending_clean = -1;

/* ========== 前置声明（必须放在所有调用之前） ========== */
static long trace_file_size(void);
static void trace_truncate(long size);
static void trace_wrap_locked(void);
static void trace_flush_locked(void);
static void tracewrite_locked(const char *str, size_t len);
/* ==================================================== */

/* replace string ------------------------------------------------------------*/
static int repstr(char *str, const char *pat, const char *rep) {
    int len = (int)strlen(pat);
    char buff[1024], *p, *q, *r;

    for (p = str, r = buff; *p; p = q + len) {
        if (!(q = strstr(p, pat)))
            break;
        strncpy(r, p, q - p);
        r += q - p;
        r += sprintf(r, "%s", rep);
    }
    if (p <= str)
        return 0;
    strcpy(r, p);
    strcpy(str, buff);
    return 1;
}

/* traceswap - 保留原始骨架，默认不启用 -------------------------------------*/
static void traceswap(void) {
#if 0
    time_t now;
    struct tm *tm_info;
    char path[1024];
    char time_str[64];
    int current_interval, last_interval;

    lock(&lock_trace);

    now = time(NULL);
    tm_info = localtime(&now);

    current_interval = (int)(now / INT_SWAP_TRAC);
    last_interval    = (int)(time_trace / INT_SWAP_TRAC);

    if (current_interval == last_interval) {
        unlock(&lock_trace);
        return;
    }
    time_trace = now;

    strftime(time_str, sizeof(time_str), "%Y%m%d_%H%M%S", tm_info);

    if (!reppath(file_trace, path, time_str, "", "")) {
        unlock(&lock_trace);
        return;
    }

    trace_flush_locked();
    if (fp_trace) fclose(fp_trace);
    if (!(fp_trace = fopen(path, "w"))) {
        fp_trace = stderr;
    }

    unlock(&lock_trace);
#else
    (void)repstr;   /* 避免未使用警告（repstr 保留供将来 traceswap 用） */
#endif
}

/* ---- 文件操作辅助函数 ------------------------------------------------------*/

/* 获取文件真实大小 */
static long trace_file_size(void)
{
    long cur, end;
    if (!fp_trace || fp_trace == stderr) return 0;
    cur = ftell(fp_trace);
    fseek(fp_trace, 0, SEEK_END);
    end = ftell(fp_trace);
    fseek(fp_trace, cur, SEEK_SET);
    return end;
}

/* 截断文件到 size 字节 */
static void trace_truncate(long size)
{
    if (!fp_trace || fp_trace == stderr) return;
    if (size < 0) size = 0;

    fflush(fp_trace);

#ifdef _WIN32
    _chsize_s(_fileno(fp_trace), size);
#else
    if (ftruncate(fileno(fp_trace), size) != 0) {
        /* ignore */
    }
#endif
}

/* 回绕：清空残留并回到文件头 */
static void trace_wrap_locked(void)
{
    if (trace_pending_clean > trace_max_size) {
        trace_truncate(trace_max_size);
        trace_pending_clean = -1;
    } else {
        long file_end = trace_file_size();
        if (file_end > trace_max_size) {
            trace_truncate(trace_max_size);
        }
    }
    trace_write_pos = 0;
    if (fp_trace && fp_trace != stderr)
        fseek(fp_trace, 0, SEEK_SET);
}

/* 将缓冲区落盘 */
static void trace_flush_locked(void)
{
    char  *p;
    size_t remaining;

    if (!fp_trace || trace_buff_len == 0)
        return;

    /* 情况 1：不限制大小 */
    if (trace_max_size <= 0) {
        fwrite(trace_buff, 1, trace_buff_len, fp_trace);
        trace_buff_len = 0;
        fflush(fp_trace);
        return;
    }

    /* 情况 2：启用轮转，循环落盘 */
    p         = trace_buff;
    remaining = trace_buff_len;

    while (remaining > 0) {
        long   space;
        size_t chunk;

        if (trace_write_pos >= trace_max_size)
            trace_wrap_locked();

        space = trace_max_size - trace_write_pos;
        chunk = (remaining < (size_t)space) ? remaining : (size_t)space;

        fseek(fp_trace, trace_write_pos, SEEK_SET);
        fwrite(p, 1, chunk, fp_trace);

        trace_write_pos += (long)chunk;
        p               += chunk;
        remaining       -= chunk;
    }

    trace_buff_len = 0;
    fflush(fp_trace);
}

/* 追加到缓冲区 */
static void tracewrite_locked(const char *str, size_t len)
{
    if (!fp_trace || len == 0)
        return;

    if (trace_buff_len + len > TRACE_BUFF_SIZE) {
        trace_flush_locked();
    }
    memcpy(trace_buff + trace_buff_len, str, len);
    trace_buff_len += len;
}

/* ---- 对外接口 --------------------------------------------------------------*/

extern void traceopen(const char *path)
{
    if (!*path || !(fp_trace = fopen(path, "w")))
        fp_trace = stderr;

    strncpy(file_trace, path, sizeof(file_trace) - 1);
    file_trace[sizeof(file_trace) - 1] = '\0';

    time_trace          = time(NULL);
    trace_buff_len      = 0;
    trace_write_pos     = 0;
    trace_pending_clean = -1;
    trace_max_size      = 0;

    initlock(&lock_trace);
}

extern void traceclose(void)
{
    lock(&lock_trace);
    trace_flush_locked();
    unlock(&lock_trace);

    if (fp_trace && fp_trace != stderr)
        fclose(fp_trace);

    fp_trace            = NULL;
    file_trace[0]       = '\0';
    trace_buff_len      = 0;
    trace_write_pos     = 0;
    trace_pending_clean = -1;
}

extern void tracelevel(int level) { level_trace = level; }

extern void tracesetsize(int maxM)
{
    long pos, file_end;
    long max_bytes = maxM *1024*1024;
    if (max_bytes < 0) max_bytes = 0;

    lock(&lock_trace);

    /* 先刷缓冲，保证 write_pos 反映真实位置 */
    trace_flush_locked();

    trace_max_size = max_bytes;

    if (max_bytes == 0) {
        if (fp_trace && fp_trace != stderr)
            trace_write_pos = trace_file_size();
        trace_pending_clean = -1;
        unlock(&lock_trace);
        return;
    }

    pos = trace_write_pos;

    if (pos < max_bytes) {
        /* 情形 A：只更新上限 */
    } else {
        /* 情形 B */
        file_end = trace_file_size();

        if (file_end > pos) {
            trace_truncate(pos);
        }

        trace_pending_clean = pos;
        trace_write_pos     = 0;
        if (fp_trace && fp_trace != stderr)
            fseek(fp_trace, 0, SEEK_SET);
    }

    unlock(&lock_trace);
}

extern void trace(int level, const char *format, ...)
{
    va_list ap;
    char tmp[TRACE_LINE_SIZE];
    int  n;

    if (level <= 0) {
        va_start(ap, format);
        vfprintf(stderr, format, ap);
        va_end(ap);
    }
    if (!fp_trace || level > level_trace)
        return;

    traceswap();

    n = snprintf(tmp, sizeof(tmp), "%d ", level);
    if (n < 0) n = 0;

    va_start(ap, format);
    n += vsnprintf(tmp + n, sizeof(tmp) - (size_t)n, format, ap);
    va_end(ap);

    if (n <= 0)
        return;

    if ((size_t)n >= sizeof(tmp))
        n = (int)sizeof(tmp) - 1;

    lock(&lock_trace);
    tracewrite_locked(tmp, (size_t)n);
    unlock(&lock_trace);
}

extern void tracet(int level, const char *format, ...)
{
    va_list ap;
    char tmp[TRACE_LINE_SIZE];
    int  n;

    if (!fp_trace || level > level_trace)
        return;

    traceswap();

    va_start(ap, format);
    n = vsnprintf(tmp, sizeof(tmp), format, ap);
    va_end(ap);

    if (n <= 0)
        return;
    if ((size_t)n >= sizeof(tmp))
        n = (int)sizeof(tmp) - 1;

    lock(&lock_trace);
    tracewrite_locked(tmp, (size_t)n);
    unlock(&lock_trace);
}

static void matfprint(const double A[], int n, int m, int p, int q, FILE *fp) {
    int i, j;

    for (i = 0; i < n; i++) {
        for (j = 0; j < m; j++) {
            fprintf(fp, "%.*f,", q, A[i + j * n]);
        }
        fprintf(fp, "\n");
    }
}

extern void tracemat(int level, const double *A, int n, int m, int p, int q)
{
    if (!fp_trace || level > level_trace)
        return;

    lock(&lock_trace);
    trace_flush_locked();
    matfprint(A, n, m, p, q, fp_trace);
    fflush(fp_trace);
    unlock(&lock_trace);
}

extern void traceb(int level, const uint8_t *p, int n)
{
    int  i;
    char tmp[8];
    int  len;

    if (!fp_trace || level > level_trace)
        return;

    lock(&lock_trace);
    for (i = 0; i < n; i++) {
        len = snprintf(tmp, sizeof(tmp), "%02X%s", *p++, i % 8 == 7 ? " " : "");
        if (len > 0)
            tracewrite_locked(tmp, (size_t)len);
    }
    tracewrite_locked("\n", 1);
    unlock(&lock_trace);
}

#endif /* NTRACE */
