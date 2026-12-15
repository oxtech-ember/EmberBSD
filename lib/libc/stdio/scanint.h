/*
 * Both scanners use the same length flags.  Extract the actual pointer
 * type from the caller's va_list, including for %n and unsigned input.
 */
#define SCAN_STORE(ap, flags, value, st, ut) do {			\
	if ((flags) & UNSIGNED)						\
		*va_arg(ap, ut *) = (ut)(value);			\
	else								\
		*va_arg(ap, st *) = (st)(value);			\
} while (0)

#define SCAN_INT(ap, flags, value) do {					\
	if ((flags) & POINTER)						\
		*va_arg(ap, void **) = (void *)(uintptr_t)(value);	\
	else if ((flags) & SHORTSHORT)					\
		SCAN_STORE(ap, flags, value, signed char, unsigned char);	\
	else if ((flags) & SHORT)					\
		SCAN_STORE(ap, flags, value, short, unsigned short);	\
	else if ((flags) & LONG)					\
		SCAN_STORE(ap, flags, value, long, unsigned long);	\
	else if ((flags) & LONGLONG)					\
		SCAN_STORE(ap, flags, value, long long, unsigned long long);	\
	else if ((flags) & INTMAXT)					\
		SCAN_STORE(ap, flags, value, intmax_t, uintmax_t);	\
	else if ((flags) & PTRDIFFT)					\
		SCAN_STORE(ap, flags, value, ptrdiff_t, uintptr_t);	\
	else if ((flags) & SIZET)					\
		SCAN_STORE(ap, flags, value, ssize_t, size_t);		\
	else								\
		SCAN_STORE(ap, flags, value, int, unsigned int);	\
} while (0)
