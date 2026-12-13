/*
 * usbprobe - QNX (MIB MMX) USB device lister via libusbdi.
 *
 * Lists every device on the given io-usb stacks. For the Carlinkit dongle
 * (vendor 0x1314), or every device with -a, it attaches read-only and dumps
 * interfaces/endpoints. Nothing is configured, claimed or written.
 *
 * usage: usbprobe [-a] [-t secs] [/dev/io-usb/io-usb ...]
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/usbdi.h>

#define CARLINKIT_VID 0x1314

static int g_all;

static const char *bulk_dir(unsigned addr)
{
    return (addr & USB_ENDPOINT_IN) ? "IN " : "OUT";
}

static void dump_device(struct usbd_connection *c, usbd_device_instance_t *inst)
{
    struct usbd_device *dev;
    struct usbd_desc_node *node;
    usbd_device_descriptor_t *dd;
    usbd_configuration_descriptor_t *cd;
    int rc, cfg, ifn, alt, ep;

    rc = usbd_attach(c, inst, 0, &dev);
    if (rc != EOK) {
        printf("    attach failed: %s (device probably owned by a driver)\n", strerror(rc));
        return;
    }
    dd = usbd_device_descriptor(dev, &node);
    if (dd) {
        char *mfg = dd->iManufacturer ? usbd_string(dev, dd->iManufacturer, 0) : NULL;
        char *prod = dd->iProduct ? usbd_string(dev, dd->iProduct, 0) : NULL;
        printf("    USB %x.%02x, class %02x, %u config(s), maxpkt0 %u, \"%s\" \"%s\"\n",
               dd->bcdUSB >> 8, dd->bcdUSB & 0xff, dd->bDeviceClass, dd->bNumConfigurations,
               dd->bMaxPacketSize0, mfg ? mfg : "", prod ? prod : "");
    }
    for (cfg = 1; dd && cfg <= dd->bNumConfigurations; cfg++) {
        cd = usbd_configuration_descriptor(dev, (_Uint8t)cfg, &node);
        if (!cd)
            continue;
        printf("    config %d: %u interface(s), MaxPower %u mA\n", cfg, cd->bNumInterfaces,
               cd->MaxPower * 2u);
        for (ifn = 0; ifn < cd->bNumInterfaces; ifn++) {
            for (alt = 0; alt < 8; alt++) {
                usbd_interface_descriptor_t *id =
                    usbd_interface_descriptor(dev, (_Uint8t)cfg, (_Uint8t)ifn, (_Uint8t)alt, &node);
                if (!id)
                    break;
                printf("      iface %d alt %d: class %02x/%02x/%02x, %u endpoint(s)\n", ifn, alt,
                       id->bInterfaceClass, id->bInterfaceSubClass, id->bInterfaceProtocol,
                       id->bNumEndpoints);
                /* the interface node's endpoint children by index (the MIB's
                 * usbd_endpoint_descriptor() takes an ADDRESS, runs 16/17) */
                struct usbd_desc_node *ifnode = node, *en;
                for (ep = 0; ep < 32; ep++) {
                    usbd_endpoint_descriptor_t *ed =
                        (usbd_endpoint_descriptor_t *)usbd_parse_descriptors(dev, ifnode, USB_DESC_ENDPOINT, ep, &en);
                    if (!ed)
                        break;
                    printf("        ep 0x%02x %s attr %02x%s maxpkt %u\n", ed->bEndpointAddress,
                           bulk_dir(ed->bEndpointAddress), ed->bmAttributes,
                           (ed->bmAttributes & 3) == USB_ATTRIB_BULK ? " (bulk)" : "", ed->wMaxPacketSize);
                }
                { /* and by address, as carplayd's fallback does */
                    usbd_endpoint_descriptor_t *o = usbd_endpoint_descriptor(dev, (_Uint8t)cfg, (_Uint8t)ifn,
                                                                             (_Uint8t)alt, 0x01, &en);
                    usbd_endpoint_descriptor_t *i = usbd_endpoint_descriptor(dev, (_Uint8t)cfg, (_Uint8t)ifn,
                                                                             (_Uint8t)alt, 0x81, &en);
                    printf("        by address: 0x01 %s, 0x81 %s\n", o ? "found" : "-", i ? "found" : "-");
                }
            }
        }
    }
    usbd_detach(dev);
}

static void on_insert(struct usbd_connection *c, usbd_device_instance_t *inst)
{
    int is_dongle = inst->ident.vendor == CARLINKIT_VID;

    printf("  bus %u dev %u: %04x:%04x class %02x/%02x/%02x cfg %u iface %u%s\n",
           inst->path, inst->devno, (unsigned)inst->ident.vendor, (unsigned)inst->ident.device,
           (unsigned)inst->ident.dclass, (unsigned)inst->ident.subclass,
           (unsigned)inst->ident.protocol, (unsigned)inst->config, (unsigned)inst->iface,
           is_dongle ? "   <== Carlinkit dongle" : "");
    if (is_dongle || g_all)
        dump_device(c, inst);
    fflush(stdout);
}

static void on_remove(struct usbd_connection *c, usbd_device_instance_t *inst)
{
    (void)c;
    printf("  removed bus %u dev %u\n", inst->path, inst->devno);
}

static void probe(const char *path, int secs)
{
    usbd_funcs_t funcs = { _USBDI_NFUNCS, on_insert, on_remove, NULL };
    usbd_device_ident_t ident = { USBD_CONNECT_WILDCARD, USBD_CONNECT_WILDCARD,
                                  USBD_CONNECT_WILDCARD, USBD_CONNECT_WILDCARD,
                                  USBD_CONNECT_WILDCARD };
    usbd_connect_parm_t parm;
    struct usbd_connection *conn;
    int rc;

    memset(&parm, 0, sizeof(parm));
    parm.path = path;
    parm.vusb = USB_VERSION;
    parm.vusbd = USBD_VERSION;
    parm.ident = &ident;
    parm.funcs = &funcs;
    parm.connect_wait = 5;

    printf("== %s\n", path);
    rc = usbd_connect(&parm, &conn);
    if (rc != EOK) {
        printf("  usbd_connect failed: %s\n", strerror(rc));
        return;
    }
    sleep((unsigned)secs); /* insertion callbacks fire for present devices */
    usbd_disconnect(conn);
}

int main(int argc, char **argv)
{
    static const char *defaults[] = { "/dev/io-usb/io-usb", "/dev/io-usb/io-usb1" };
    int secs = 3, opt, i;

    while ((opt = getopt(argc, argv, "at:")) != -1) {
        if (opt == 'a')
            g_all = 1;
        else if (opt == 't')
            secs = atoi(optarg);
        else {
            fprintf(stderr, "usage: usbprobe [-a] [-t secs] [io-usb path ...]\n");
            return 2;
        }
    }
    if (optind < argc)
        for (i = optind; i < argc; i++)
            probe(argv[i], secs);
    else
        for (i = 0; i < 2; i++)
            probe(defaults[i], secs);
    return 0;
}
