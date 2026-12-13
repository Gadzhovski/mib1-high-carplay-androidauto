/*
 * QNX 6.5 sysroot + GCC 8.5 fix: QNX's <stdint.h> leaves __SIZE_T defined as
 * the pending size_t type (QNX headers do `typedef __SIZE_T size_t; #undef
 * __SIZE_T`). GCC's own <stddef.h> uses the same name as its "size_t already
 * defined" guard and skips the typedef, so `stdint.h` then `stddef.h` leaves
 * size_t undefined. Do the QNX-style typedef first, then the real header.
 */
#if defined(__SIZE_T) && !defined(_GCC_SIZE_T) /* GCC leaves __SIZE_T defined empty as its own guard */
typedef __SIZE_T size_t;
#undef __SIZE_T
#endif
#include_next <stddef.h>
