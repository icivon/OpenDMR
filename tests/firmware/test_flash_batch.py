"""src/drivers/flash.c on a simulated flash: a batch open on one task neither holds back nor drops another task's
writes. The C test is tools/custom_data/test_flash_batch.c"""
from testlib.cc import CProgram

FLASH_BATCH = CProgram('flash_batch',
                       sources=('tools/custom_data/test_flash_batch.c', 'tools/custom_data/flashsim.c',
                                'src/drivers/flash.c'),
                       includes=('tools/custom_data', 'src/config', 'src/hal', 'src/drivers', 'src/freertos/include',
                                 'src/freertos/portable/CK803'),
                       # clang on arm64: the CPU's register asm in src/hal/hal.h and portmacro.h, never called on the PC
                       flags=('-Wno-asm-operand-widths',))


def test_flash_batch(check_c):
    check_c(FLASH_BATCH)
