.syntax unified
.arm

#if DR_GAME == 9
.section .text.double_rock_mm9_aot,"ax",%progbits
.balign 4096
.global double_rock_mm9_aot_code_begin
.type double_rock_mm9_aot_code_begin, %object

double_rock_mm9_aot_code_begin:
#if DR_COOP
.incbin "mm9-v19-aot/code.bin"
#else
.incbin "mm9-aot/code.bin"
#endif

.global double_rock_mm9_aot_code_end
double_rock_mm9_aot_code_end:
.size double_rock_mm9_aot_code_begin, .-double_rock_mm9_aot_code_begin
#elif DR_GAME == 10
.section .text.double_rock_mm10_aot,"ax",%progbits
.balign 4096
.global double_rock_mm10_aot_code_begin
.type double_rock_mm10_aot_code_begin, %object

double_rock_mm10_aot_code_begin:
#if DR_COOP
.incbin "mm10-v19-aot/code.bin"
#else
.incbin "mm10-aot/code.bin"
#endif

.global double_rock_mm10_aot_code_end
double_rock_mm10_aot_code_end:
.size double_rock_mm10_aot_code_begin, .-double_rock_mm10_aot_code_begin
#else
#error "DR_GAME must be 9 or 10"
#endif
