#ifndef TERM_IO_H
#define TERM_IO_H

#include <stdbool.h>

bool term_io_setup(void);

void term_io_restore(void);

void term_io_get_size(int *cols, int *rows);

bool term_io_key_ready(int timeout_ms);

int term_io_read_byte(void);

bool term_io_has_line_drawing(void);

#endif
