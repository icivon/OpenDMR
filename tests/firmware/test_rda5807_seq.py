"""Check DM-36 sequential writes at the GPIO boundary."""
from testlib.cc import CProgram


def test_rda5807_seq(check_c):
    check_c(CProgram('rda5807_seq', sources=('tools/rda5807/test_rda5807_seq.c',),
                     includes=('tools/rda5807', 'src/drivers'), flags=('-DBOARD_DM36=1',)))
