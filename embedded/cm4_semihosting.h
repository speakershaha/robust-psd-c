#ifndef CM4_SEMIHOSTING_H
#define CM4_SEMIHOSTING_H

#include <stdint.h>

static inline void cm4_semihost_call(uint32_t operation, const void *argument)
{
    register uint32_t r0 __asm__("r0") = operation;
    register const void *r1 __asm__("r1") = argument;
    __asm__ volatile("bkpt #0xab" : "+r"(r0) : "r"(r1) : "memory", "cc");
}

static inline void cm4_write(const char *message)
{
    cm4_semihost_call(0x04, message); /* SYS_WRITE0 */
}

static inline __attribute__((noreturn)) void cm4_exit(uint32_t code)
{
    const uint32_t args[] = {0x20026, code}; /* ADP_Stopped_ApplicationExit */
    cm4_semihost_call(0x20, args); /* SYS_EXIT_EXTENDED */
    for (;;) {}
}

#endif
