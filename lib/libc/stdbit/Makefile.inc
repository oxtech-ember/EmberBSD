# <stdbit.h>: bit and byte utilities (C23 7.18)

.PATH: ${.PARSEDIR}

MAN+=	stdbit.3
.for op in bit_ceil bit_floor bit_width count_ones count_zeros \
	first_leading_one first_leading_zero first_trailing_one \
	first_trailing_zero has_single_bit leading_ones leading_zeros \
	trailing_ones trailing_zeros
SRCS+=	stdc_${op}.c
MAN+=	stdc_${op}.3
.for suffix in uc us ui ul ull
MLINKS+=	stdc_${op}.3 stdc_${op}_${suffix}.3
.endfor
.endfor
