.section .rodata.module,"a"
.balign 8
.global real_module
.global real_module_end
real_module:
#ifndef EARC_KO
#define EARC_KO "/kmod/out/earc_route-4.4.ko"
#endif
.incbin EARC_KO
real_module_end:
