/* config.h for building libusb as part of Lightswitch (Windows, MSVC or MinGW/clang) */
#ifndef LIGHTSWITCH_LIBUSB_CONFIG_H
#define LIGHTSWITCH_LIBUSB_CONFIG_H

#if defined(_MSC_VER)
#define _TIMESPEC_DEFINED 1
#pragma warning(disable:4127 4200 4201 4324 4996)
#define PRINTF_FORMAT(a, b)
#else
#define PRINTF_FORMAT(a, b) __attribute__ ((__format__ (__printf__, a, b)))
#define HAVE_STRUCT_TIMESPEC 1
#endif

#define DEFAULT_VISIBILITY
#define PLATFORM_WINDOWS 1
/* Logging disabled: keeps the binary small, Lightswitch reports errors itself */
/* #undef ENABLE_LOGGING */

#endif
