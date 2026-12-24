/* cgltf: reads glTF files. See LICENSE. */
#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <math.h>
/* atof() expects a comma where the system speaks French: numbers are read here instead. */
static double plain_number(const char *s)
{
    double m = 0;
    int e = 0, neg = 0;
    while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n') ++s;
    if (*s == '-' || *s == '+') neg = *s++ == '-';
    for (; *s >= '0' && *s <= '9'; ++s) m = m * 10 + (*s - '0');
    if (*s == '.') for (++s; *s >= '0' && *s <= '9'; ++s) { m = m * 10 + (*s - '0'); --e; }
    if (*s == 'e' || *s == 'E') {
        int en = 0, x = 0;
        ++s;
        if (*s == '-' || *s == '+') en = *s++ == '-';
        for (; *s >= '0' && *s <= '9'; ++s) if (x < 10000) x = x * 10 + (*s - '0');
        e += en ? -x : x;
    }
    m = e ? m * pow(10.0, e) : m;
    return neg ? -m : m;
}
#define CGLTF_ATOF(str) plain_number(str)
#define CGLTF_IMPLEMENTATION
#include "cgltf.h"
