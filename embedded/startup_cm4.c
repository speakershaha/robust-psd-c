#include <stdint.h>

#ifdef RPSD_QEMU_SEMIHOSTING
#include "cm4_semihosting.h"
#endif

extern uint32_t _estack, _sidata[], _sdata[], _edata[], _sbss[], _ebss[];
int main(void);
void Reset_Handler(void);

/* libm can report errors in this single-threaded firmware without linking
 * newlib's reentrancy state and its stdio dependencies. */
int *__wrap___errno(void)
{
    static int math_errno;
    return &math_errno;
}

static __attribute__((noreturn)) void stop(const char *message)
{
#ifdef RPSD_QEMU_SEMIHOSTING
    cm4_write(message);
    cm4_exit(1);
#else
    (void)message;
    for (;;) {}
#endif
}

static void NMI_Handler(void)        { stop("FAIL: NMI\n"); }
static void HardFault_Handler(void)  { stop("FAIL: HardFault\n"); }
static void MemManage_Handler(void)  { stop("FAIL: MemManage\n"); }
static void BusFault_Handler(void)   { stop("FAIL: BusFault\n"); }
static void UsageFault_Handler(void) { stop("FAIL: UsageFault\n"); }
static void Default_Handler(void)    { stop("FAIL: unexpected exception\n"); }

__attribute__((used, section(".isr_vector"), aligned(128)))
const struct {
    const uint32_t *stack;
    void (*handlers[15])(void);
} cm4_vectors = {
    &_estack,
    {Reset_Handler, NMI_Handler, HardFault_Handler, MemManage_Handler, BusFault_Handler,
     UsageFault_Handler, 0, 0, 0, 0, Default_Handler, Default_Handler, 0,
     Default_Handler, Default_Handler}
};

static __attribute__((used, noinline, noreturn)) void cm4_reset_c(void)
{
    const uint32_t *source = _sidata;
    volatile uint32_t *dest;

    for (dest = _sdata; dest < _edata; ++dest)
        *dest = *source++;
    for (dest = _sbss; dest < _ebss; ++dest)
        *dest = 0;
    (void)main();
    stop("FAIL: main returned\n");
}

__attribute__((naked)) void Reset_Handler(void)
{
    /* Enable CP10 and CP11 before a compiler-generated prologue can use the FPU. */
    __asm__ volatile(
        "ldr r0, =0xe000ed88\n"
        "ldr r1, [r0]\n"
        "orr r1, r1, #0x00f00000\n"
        "str r1, [r0]\n"
        "dsb\n"
        "isb\n"
        "b cm4_reset_c\n");
}
