#ifndef CLACK_CORE_COMPAT_H
#define CLACK_CORE_COMPAT_H

#if defined(__MINGW32__)
#define CLACK_PRINTF(fmt_index, first_arg) __attribute__((format(gnu_printf, fmt_index, first_arg)))
#else
#define CLACK_PRINTF(fmt_index, first_arg) __attribute__((format(printf, fmt_index, first_arg)))
#endif

#endif
