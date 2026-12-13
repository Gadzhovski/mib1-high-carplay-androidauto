/* Host-only shim: QNX base types used by <sys/usbdi.h> / <sys/usb100.h>. */
#include <stdint.h>
#include <sys/cdefs.h>
typedef uint8_t _Uint8t;
typedef int8_t _Int8t;
typedef uint16_t _Uint16t;
typedef int16_t _Int16t;
typedef uint32_t _Uint32t;
typedef int32_t _Int32t;
typedef uint32_t _uint32;
typedef int32_t _int32;
typedef uint64_t paddr_t;
#ifndef EOK
#define EOK 0
#endif
#define __SRCVERSION(x)
struct usbd_connection;
