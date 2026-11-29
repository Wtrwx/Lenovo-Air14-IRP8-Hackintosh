#ifndef AIR14_IVF_H
#define AIR14_IVF_H

#include <dav1d/dav1d.h>
#include <stdio.h>

int air14_ivf_read_header(FILE *);
// Return 1 for one owned packet, 0 at EOF, or a negative dav1d error.
int air14_ivf_read_packet(FILE *, Dav1dData *);

#endif
