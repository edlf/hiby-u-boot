/* host test stub: the kernel-style types the SPL headers use */
#ifndef __TEST_LINUX_TYPES_H
#define __TEST_LINUX_TYPES_H
#include <stdint.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
typedef unsigned long ulong;
#define __noreturn __attribute__((noreturn))
#endif
