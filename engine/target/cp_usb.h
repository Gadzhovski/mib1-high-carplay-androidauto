/*
 * cp_usb.h - Carlinkit dongle transport on QNX libusbdi (io-usb): waits for
 * the dongle (VID 0x1314), attaches its vendor-specific interface (leaving
 * the mass-storage one to devb-umass) and does synchronous bulk transfers.
 * Used by cpdongle (capture tool) and carplayd. One dongle per process.
 */
#ifndef CP_USB_H
#define CP_USB_H

#include <stddef.h>
#include <stdint.h>

#define CARLINKIT_VID 0x1314

typedef struct cp_usb cp_usb;

/* Connects to io-usb at path (e.g. /dev/io-usb/io-usb) and waits up to
 * wait_s seconds (< 0: forever, until *stop) for the dongle. Prints what it
 * finds. NULL on failure (reason printed). */
cp_usb *cp_usb_open(const char *path, int wait_s, volatile int *stop);

/* Bulk IN: up to the internal buffer size; returns bytes (0 on timeout) and
 * points *data at them, or -1 on error. */
long cp_usb_read(cp_usb *u, const uint8_t **data, unsigned timeout_ms);
/* timeout_ms 0: wait until data comes (USBD_TIME_INFINITY), as the MIB's own
 * bulk drivers do (devnp-ecmplus). Run 18: a read whose timeout ran out while
 * a message header was arriving lost it (framing errors, broken video).
 * cp_usb_cancel (any thread) ends a waiting read: it returns 0. */
void cp_usb_cancel(cp_usb *u);

/* Bulk OUT of one message; 0 when all n bytes were sent. */
int cp_usb_write(cp_usb *u, const uint8_t *b, size_t n);

/* 1 once io-usb reported the dongle as removed. */
int cp_usb_removed(cp_usb *u);

void cp_usb_close(cp_usb *u);

#endif
