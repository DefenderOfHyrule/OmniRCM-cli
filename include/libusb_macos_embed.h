#ifndef LIBUSB_MACOS_EMBED_H
#define LIBUSB_MACOS_EMBED_H

#ifdef __APPLE__

#include <stddef.h>
#include <stdbool.h>

bool libusb_macos_embed_ensure_loaded(char *err, size_t errlen);

#endif

#endif
