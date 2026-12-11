#ifndef CLACK_CORE_COMPAT_H
#define CLACK_CORE_COMPAT_H

// Compiler differences that leak into headers (Part 17). Only things every
// module needs belong here; OS APIs live in src/platform/.

// printf-style format checking. MinGW-w64's GCC reads plain `printf` as the
// Microsoft dialect (no %zu, %llu checks differ); our code is built with
// __USE_MINGW_ANSI_STDIO=1 and always means the C99 one.
#if defined(__MINGW32__)
#define CLACK_PRINTF(fmt_index, first_arg) __attribute__((format(gnu_printf, fmt_index, first_arg)))
#else
#define CLACK_PRINTF(fmt_index, first_arg) __attribute__((format(printf, fmt_index, first_arg)))
#endif

#endif
