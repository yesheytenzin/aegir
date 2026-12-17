#ifndef AEGIR_COMMON_IO_H
#define AEGIR_COMMON_IO_H

#include <stdbool.h>
#include <stddef.h>

/* Write all bytes to fd, retrying on EINTR and short writes.
 * Returns true iff every byte was written. len == 0 succeeds without
 * dereferencing data. */
bool io_write_all(int fd, const void *data, size_t len);

#endif
