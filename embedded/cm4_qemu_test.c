#include "cm4_golden_checks.h"
#include "cm4_semihosting.h"

static volatile uint32_t data_word = UINT32_C(0x52505344);
static volatile uint32_t bss_word;

int main(void)
{
    const char *failure;
    if (data_word != UINT32_C(0x52505344) || bss_word != 0) {
        cm4_write("FAIL: Cortex-M4F startup data/BSS\n");
        cm4_exit(1);
    }
    cm4_write("PASS: Cortex-M4F startup data/BSS\n");
    failure = cm4_golden_checks(cm4_write);
    if (failure) {
        cm4_write(failure);
        cm4_exit(1);
    }
    cm4_write("Cortex-M4F golden checks: PASS\n");
    cm4_exit(0);
}
