#include <lk/asm.h>

.section .rodata.rk_dtb, "a"
.balign 8
DATA(rk_dtb)
    .incbin RK_DTB_BIN
END_DATA(rk_dtb)
DATA(rk_dtb_end)
END_DATA(rk_dtb_end)
