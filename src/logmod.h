#ifndef TRACE_H
#define TRACE_H
#include <stdint.h>

#ifdef WIN_DLL
#define EXPORT __declspec(dllexport) /* for Windows DLL */
#else
#define EXPORT extern
#endif

#define INT_SWAP_TRAC 86400.0 /* swap interval of trace file (s) */

/* debug trace functions -----------------------------------------------------*/
EXPORT void traceopen(const char *file);
EXPORT void traceclose(void);
EXPORT void tracelevel(int level);
EXPORT void trace(int level, const char *format, ...);
EXPORT void tracet(int level, const char *format, ...);
EXPORT void tracemat(int level, const double *A, int n, int m, int p, int q);
// EXPORT void traceobs (int level, const obsd_t *obs, int n);
// EXPORT void traceeph (int level, const eph_t  *eph);
// EXPORT void tracegeph(int level, const geph_t *geph);
// EXPORT void tracenav (int level, const nav_t *nav);
// EXPORT void tracegnav(int level, const nav_t *nav);
// EXPORT void tracehnav(int level, const nav_t *nav);
// EXPORT void tracepeph(int level, const nav_t *nav);
// EXPORT void tracepclk(int level, const nav_t *nav);
EXPORT void traceb(int level, const uint8_t *p, int n);
EXPORT int gettracelevel(void);
EXPORT void tracesetsize(int maxM); // unit: m /* <=0 = unlimited */

#endif
