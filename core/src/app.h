#ifndef TV_APP_H
#define TV_APP_H

#include "cli.h"

/* Runs the interactive viewer until quit. Returns an enum tv_error. */
int app_run(const struct options *opt);

/* --caps: prints what the terminal reports and what basi would use. */
int app_print_caps(const struct options *opt);

#endif
