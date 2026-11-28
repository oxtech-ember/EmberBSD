/* Fixed-width types: glibc <sys/types.h> does not define uint8_t. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define Static static
#define uimin(a,b) ((unsigned)(a) < (unsigned)(b) ? (unsigned)(a) : (unsigned)(b))
#define aprint_normal printf
